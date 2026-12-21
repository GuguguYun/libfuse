/*
 * FUSE: Filesystem in Userspace
 *
 * Check that the high-level API answers a RENAME of a name onto itself
 * (issue #1686) instead of waiting forever for its own path lock, and that
 * it does not pass such a rename to the filesystem.
 *
 * Requests go over a socket pair, without a mount.
 *
 * This program can be distributed under the terms of the GNU GPLv2.
 * See the file GPL2.txt.
 */

#define FUSE_USE_VERSION FUSE_MAKE_VERSION(3, 19)

#include <fuse.h>
#include <fuse_lowlevel.h>
#include <fuse_kernel.h>

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif

static uint64_t unique;
static int peer_fd;
static int renames;
static unsigned char reply[4096];

static int t_getattr(const char *path, struct stat *st,
		     struct fuse_file_info *fi)
{
	(void)fi;
	memset(st, 0, sizeof(*st));
	st->st_mode = strcmp(path, "/") == 0 ? S_IFDIR | 0755 : S_IFREG | 0644;
	st->st_nlink = 1;
	return 0;
}

static int t_rename(const char *from, const char *to, unsigned int flags)
{
	(void)from;
	(void)to;
	(void)flags;
	renames++;
	return 0;
}

static const struct fuse_operations t_ops = {
	.getattr = t_getattr,
	.rename = t_rename,
};

static void hung(int sig)
{
	static const char msg[] = "a rename of \"f\" onto itself got no reply\n";

	(void)sig;
	if (write(STDERR_FILENO, msg, sizeof(msg) - 1) == -1) {
		/* nothing to do */
	}
	_exit(1);
}

/* Return the error of the reply, and its payload in *out */
static int request(struct fuse_session *se, uint32_t opcode, uint64_t nodeid,
		   const void *body, size_t size, void **out)
{
	unsigned char in[256];
	struct fuse_in_header *h = (struct fuse_in_header *)in;
	struct fuse_out_header *oh = (struct fuse_out_header *)reply;
	struct fuse_buf buf;
	ssize_t res;

	memset(in, 0, sizeof(*h));
	h->len = sizeof(*h) + size;
	h->opcode = opcode;
	h->unique = ++unique;
	h->nodeid = nodeid;
	h->uid = getuid();
	h->gid = getgid();
	h->pid = getpid();
	memcpy(in + sizeof(*h), body, size);
	buf = (struct fuse_buf){ .size = h->len, .mem = in };
	fuse_session_process_buf(se, &buf);

	res = recv(peer_fd, reply, sizeof(reply), MSG_DONTWAIT);
	if (res < (ssize_t)sizeof(*oh) || oh->len != (uint32_t)res) {
		fprintf(stderr, "opcode %u: the reply is missing or incomplete\n",
			opcode);
		exit(1);
	}
	if (out)
		*out = reply + sizeof(*oh);
	return oh->error;
}

/* RENAME2 of "f" onto itself in the root, with flags */
static int rename_self(struct fuse_session *se, uint32_t flags)
{
	struct fuse_rename2_in arg = { .newdir = FUSE_ROOT_ID, .flags = flags };
	unsigned char in[sizeof(arg) + sizeof("f\0f")];

	memcpy(in, &arg, sizeof(arg));
	memcpy(in + sizeof(arg), "f\0f", sizeof("f\0f"));
	return request(se, FUSE_RENAME2, FUSE_ROOT_ID, in, sizeof(in), NULL);
}

int main(int argc, char *argv[])
{
	struct fuse_args args = FUSE_ARGS_INIT(1, argv);
	struct fuse_init_in init = {
		.major = FUSE_KERNEL_VERSION,
		.minor = 31,
	};
	struct fuse_session *se;
	char mountpoint[32];
	struct fuse *f;
	int err = 0;
	int res;
	int sv[2];

	(void)argc;
	if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) == -1) {
		perror("socketpair");
		return 1;
	}
	peer_fd = sv[1];
	f = fuse_new(&args, &t_ops, sizeof(t_ops), NULL);
	if (f == NULL) {
		fprintf(stderr, "fuse_new failed\n");
		return 1;
	}
	snprintf(mountpoint, sizeof(mountpoint), "/dev/fd/%d", sv[0]);
	if (fuse_mount(f, mountpoint) != 0) {
		fprintf(stderr, "fuse_mount(%s) failed\n", mountpoint);
		return 1;
	}
	se = fuse_get_session(f);

	if (request(se, FUSE_INIT, 0, &init, sizeof(init), NULL) != 0 ||
	    request(se, FUSE_LOOKUP, FUSE_ROOT_ID, "f", sizeof("f"), NULL) != 0) {
		fprintf(stderr, "INIT or LOOKUP of \"f\" failed\n");
		return 1;
	}

	/* Without a fix, the request below never returns */
	signal(SIGALRM, hung);
	alarm(10);

	res = rename_self(se, 0);
	printf("rename of \"f\" onto itself: %s\n", strerror(-res));
	if (res != 0)
		err = 1;

	res = rename_self(se, RENAME_NOREPLACE);
	printf("rename of \"f\" onto itself, RENAME_NOREPLACE: %s\n",
	       strerror(-res));
	if (res != -EEXIST)
		err = 1;

	alarm(0);
	if (renames) {
		printf("the filesystem's rename was called %d times\n", renames);
		err = 1;
	}

	fuse_destroy(f);
	fuse_opt_free_args(&args);
	close(sv[1]);
	return err;
}
