#pragma once

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

// The door and the engine talk over one local socket that keeps message
// boundaries, locks permissions to the current user, verifies peer UID on
// every accepted connection, and tells each side when the other is gone.

typedef struct DriveMessageStorage {
	char *text;
	long status;
	int heapAllocated;
} *DriveMessageHandle;

static char driveMessageEmptyText[1] = { '\0' };
static struct DriveMessageStorage driveMessageEmptySentinel = { driveMessageEmptyText, 0L, 0 };
static struct DriveMessageStorage driveMessageClosedSentinel = { driveMessageEmptyText, -1L, 0 };

static inline void driveMessageRelease(DriveMessageHandle handle) {
	if (!handle || !handle->heapAllocated) { return; }
	free(handle->text);
	free(handle);
}

static inline long driveMessageStatus(DriveMessageHandle handle) {
	return handle ? handle->status : -1L;
}

static inline const char *driveMessageText(DriveMessageHandle handle) {
	return (handle && handle->status > 0L && handle->text) ? handle->text : "";
}

static inline int driveChannelAddress(struct sockaddr_un* address, const char* path) {
	memset(address, 0, sizeof(*address));
	address->sun_family = AF_UNIX;
	if (!path || strlen(path) >= sizeof(address->sun_path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	strcpy(address->sun_path, path);
	return 0;
}

static inline int driveChannelConfigureFd(int descriptor, int nonblocking) {
	int flags = fcntl(descriptor, F_GETFD);
	if (flags < 0 || fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC) != 0) { return -1; }
	if (nonblocking) {
		int statusFlags = fcntl(descriptor, F_GETFL);
		if (statusFlags < 0 || fcntl(descriptor, F_SETFL, statusFlags | O_NONBLOCK) != 0) { return -1; }
	}
#ifdef SO_NOSIGPIPE
	int one = 1;
	(void)setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
	return 0;
}

// Verify the socket's parent runtime directory is a real directory owned by the
// effective user and locked to mode 0700.
static inline int driveChannelSecureParentDir(const char* path) {
	if (!path || path[0] == '\0') {
		errno = EINVAL;
		return -1;
	}
	const char* slash = strrchr(path, '/');
	char dirBuf[1024];
	const char* dir = ".";
	if (slash) {
		size_t dirLen = (size_t)(slash - path);
		if (dirLen == 0) {
			dir = "/";
		} else {
			if (dirLen >= sizeof(dirBuf)) {
				errno = ENAMETOOLONG;
				return -1;
			}
			memcpy(dirBuf, path, dirLen);
			dirBuf[dirLen] = '\0';
			dir = dirBuf;
		}
	}
	struct stat st;
	if (lstat(dir, &st) != 0) {
		if (errno != ENOENT || mkdir(dir, 0700) != 0) { return -1; }
		if (lstat(dir, &st) != 0) { return -1; }
	}
	if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid()) {
		errno = EACCES;
		return -1;
	}
	if (chmod(dir, 0700) != 0) { return -1; }
	return 0;
}

// Return the peer effective UID of a connected local socket, or -1 on failure.
static inline long driveChannelPeerUid(int descriptor) {
	if (descriptor < 0) {
		errno = EBADF;
		return -1L;
	}
#if defined(__linux__)
	struct ucred cred;
	socklen_t credLen = (socklen_t)sizeof(cred);
	if (getsockopt(descriptor, SOL_SOCKET, SO_PEERCRED, &cred, &credLen) != 0 || credLen != (socklen_t)sizeof(cred)) {
		return -1L;
	}
	return (long)cred.uid;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
	uid_t peerUid = (uid_t)0;
	gid_t peerGid = (gid_t)0;
	if (getpeereid(descriptor, &peerUid, &peerGid) != 0) { return -1L; }
	return (long)peerUid;
#else
	errno = ENOTSUP;
	return -1L;
#endif
}

// Listen at `path` (mode 0600 inside a 0700 runtime directory), replacing a stale socket:
// returns the descriptor, or -1.
static inline int driveChannelListen(const char* path) {
	struct sockaddr_un address;
	int descriptor;
	if (driveChannelAddress(&address, path) != 0) { return -1; }
	if (driveChannelSecureParentDir(path) != 0) { return -1; }
#if defined(__linux__)
	descriptor = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (descriptor < 0) { return -1; }
#else
	descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
	if (descriptor < 0) { return -1; }
	if (driveChannelConfigureFd(descriptor, 1) != 0) {
		close(descriptor);
		return -1;
	}
#endif
	unlink(path);
	(void)fchmod(descriptor, 0600);
	if (bind(descriptor, (struct sockaddr*)&address, (socklen_t)sizeof(address)) != 0) {
		close(descriptor);
		return -1;
	}
	if (chmod(path, 0600) != 0 || listen(descriptor, 16) != 0) {
		int saved = errno;
		unlink(path);
		close(descriptor);
		errno = saved;
		return -1;
	}
	return descriptor;
}

// The next waiting connection from the same effective UID, or -1 when there is none
// or the peer UID does not match `geteuid()`.
static inline int driveChannelAccept(int listener) {
	int client;
#if defined(__linux__)
	client = accept4(listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (client < 0) { return -1; }
#else
	client = accept(listener, NULL, NULL);
	if (client < 0) { return -1; }
	if (driveChannelConfigureFd(client, 1) != 0) {
		close(client);
		return -1;
	}
#endif
	long peer = driveChannelPeerUid(client);
	if (peer < 0L || (uid_t)peer != geteuid()) {
		close(client);
		errno = EACCES;
		return -1;
	}
	return client;
}

static inline int driveChannelConnect(const char* path) {
	struct sockaddr_un address;
	int descriptor;
	if (driveChannelAddress(&address, path) != 0) { return -1; }
#if defined(__linux__)
	descriptor = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (descriptor < 0) { return -1; }
#else
	descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
	if (descriptor < 0) { return -1; }
	if (driveChannelConfigureFd(descriptor, 0) != 0) {
		close(descriptor);
		return -1;
	}
#endif
	if (connect(descriptor, (struct sockaddr*)&address, (socklen_t)sizeof(address)) != 0) {
		close(descriptor);
		return -1;
	}
	return descriptor;
}

static inline void driveChannelClose(int descriptor) {
	if (descriptor >= 0) { close(descriptor); }
}

// 0, or -1 when the other side is gone or not keeping up.
static inline int driveChannelSend(int descriptor, const char* message) {
	if (descriptor < 0 || !message) { return -1; }
	size_t length = strlen(message);
	if (length == 0 || length > 65536u) { return -1; }
#if defined(__linux__)
	return send(descriptor, message, length, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 ? -1 : 0;
#else
	unsigned char stackFrame[4100];
	unsigned char* frame = stackFrame;
	int allocated = 0;
	size_t total = 4u + length;
	if (total > sizeof(stackFrame)) {
		frame = (unsigned char*)malloc(total);
		if (!frame) { return -1; }
		allocated = 1;
	}
	uint32_t encoded = (uint32_t)length;
	frame[0] = (unsigned char)((encoded >> 24) & 0xFFu);
	frame[1] = (unsigned char)((encoded >> 16) & 0xFFu);
	frame[2] = (unsigned char)((encoded >> 8) & 0xFFu);
	frame[3] = (unsigned char)(encoded & 0xFFu);
	memcpy(frame + 4, message, length);
	size_t sent = 0;
	int result = 0;
	while (sent < total) {
		ssize_t wrote = send(descriptor, frame + sent, total - sent, MSG_DONTWAIT);
		if (wrote < 0) {
			if (errno == EINTR) { continue; }
			if ((errno == EAGAIN || errno == EWOULDBLOCK) && sent > 0) {
				struct pollfd pfd;
				pfd.fd = descriptor;
				pfd.events = POLLOUT;
				pfd.revents = 0;
				if (poll(&pfd, 1, 200) > 0) { continue; }
			}
			result = -1;
			break;
		}
		if (wrote == 0) {
			result = -1;
			break;
		}
		sent += (size_t)wrote;
	}
	if (allocated) { free(frame); }
	return result;
#endif
}

static inline DriveMessageHandle driveChannelMakeMessage(const char* data, size_t length) {
	DriveMessageHandle handle = (DriveMessageHandle)malloc(sizeof(*handle));
	if (!handle) { return &driveMessageClosedSentinel; }
	handle->text = (char*)malloc(length + 1u);
	if (!handle->text) {
		free(handle);
		return &driveMessageClosedSentinel;
	}
	memcpy(handle->text, data, length);
	handle->text[length] = '\0';
	handle->status = (long)length;
	handle->heapAllocated = 1;
	return handle;
}

// Receive one nonblocking message into a managed handle: status > 0 for message length,
// 0 when none is waiting, or -1 when the other side is gone.
// Performs zero heap allocation on EAGAIN, EOF, or error.
static inline DriveMessageHandle driveChannelReceiveMessage(int descriptor) {
	if (descriptor < 0) { return &driveMessageClosedSentinel; }
	char stackBuf[4096];
#if defined(__linux__)
	ssize_t length = recv(descriptor, stackBuf, sizeof(stackBuf) - 1u, MSG_DONTWAIT);
	if (length < 0) {
		return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? &driveMessageEmptySentinel : &driveMessageClosedSentinel;
	}
	if (length == 0) { return &driveMessageClosedSentinel; }
	return driveChannelMakeMessage(stackBuf, (size_t)length);
#else
	unsigned char header[4];
	ssize_t peeked = recv(descriptor, header, 4u, MSG_PEEK | MSG_DONTWAIT);
	if (peeked < 0) {
		return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? &driveMessageEmptySentinel : &driveMessageClosedSentinel;
	}
	if (peeked == 0) { return &driveMessageClosedSentinel; }
	if (peeked < 4) { return &driveMessageEmptySentinel; }
	uint32_t msgLen = ((uint32_t)header[0] << 24) | ((uint32_t)header[1] << 16) | ((uint32_t)header[2] << 8) | (uint32_t)header[3];
	if (msgLen == 0u || msgLen > 65536u) { return &driveMessageClosedSentinel; }

	// Drain the 4-byte frame header.
	size_t hdrGot = 0;
	while (hdrGot < 4u) {
		ssize_t n = recv(descriptor, header + hdrGot, 4u - hdrGot, MSG_DONTWAIT);
		if (n < 0) {
			if (errno == EINTR) { continue; }
			return &driveMessageClosedSentinel;
		}
		if (n == 0) { return &driveMessageClosedSentinel; }
		hdrGot += (size_t)n;
	}

	char* dest = stackBuf;
	int allocated = 0;
	if ((size_t)msgLen >= sizeof(stackBuf)) {
		dest = (char*)malloc((size_t)msgLen + 1u);
		if (!dest) { return &driveMessageClosedSentinel; }
		allocated = 1;
	}
	size_t got = 0;
	while (got < (size_t)msgLen) {
		ssize_t n = recv(descriptor, dest + got, (size_t)msgLen - got, MSG_DONTWAIT);
		if (n < 0) {
			if (errno == EINTR) { continue; }
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				struct pollfd pfd;
				pfd.fd = descriptor;
				pfd.events = POLLIN;
				pfd.revents = 0;
				if (poll(&pfd, 1, 200) > 0) { continue; }
			}
			if (allocated) { free(dest); }
			return &driveMessageClosedSentinel;
		}
		if (n == 0) {
			if (allocated) { free(dest); }
			return &driveMessageClosedSentinel;
		}
		got += (size_t)n;
	}
	if (allocated) {
		dest[msgLen] = '\0';
		DriveMessageHandle handle = (DriveMessageHandle)malloc(sizeof(*handle));
		if (!handle) {
			free(dest);
			return &driveMessageClosedSentinel;
		}
		handle->text = dest;
		handle->status = (long)msgLen;
		handle->heapAllocated = 1;
		return handle;
	}
	return driveChannelMakeMessage(stackBuf, (size_t)msgLen);
#endif
}

// Wait until one of up to three descriptors can be read, at most
// `milliseconds`. Returns a bit per descriptor that is ready (or gone).
static inline int driveChannelWait(int first, int second, int third, int milliseconds) {
	struct pollfd waiting[3];
	int descriptors[3];
	int count = 0;
	int ready = 0;
	int index;
	descriptors[0] = first;
	descriptors[1] = second;
	descriptors[2] = third;
	for (index = 0; index < 3; index++) {
		waiting[index].fd = descriptors[index];
		waiting[index].events = POLLIN;
		waiting[index].revents = 0;
		if (descriptors[index] >= 0) { count = index + 1; }
	}
	if (poll(waiting, (nfds_t)count, milliseconds) <= 0) { return 0; }
	for (index = 0; index < count; index++) {
		if (waiting[index].revents != 0) { ready |= 1 << index; }
	}
	return ready;
}
