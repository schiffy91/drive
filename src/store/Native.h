#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/fs.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#endif

#include "UnicodeNfc.h"

// Native filesystem, durability, process-identity, and Unicode NFC primitives
// shared across Linux and macOS.

typedef struct DriveBufferStorage {
	unsigned char *bytes;
	size_t length;
} *DriveBufferHandle;

typedef struct DriveTextStorage {
	char *text;
} *DriveTextHandle;

static inline void driveBufferRelease(DriveBufferHandle handle) {
	if (!handle) { return; }
	free(handle->bytes);
	free(handle);
}

static inline const unsigned char *driveBufferBytes(DriveBufferHandle handle) {
	static const unsigned char empty = 0;
	if (!handle || !handle->bytes) { return &empty; }
	return handle->bytes;
}

static inline int driveBufferLength(DriveBufferHandle handle) {
	return handle && handle->bytes ? (int)handle->length : 0;
}

static inline void driveTextRelease(DriveTextHandle handle) {
	if (!handle) { return; }
	free(handle->text);
	free(handle);
}

static inline const char *driveTextValue(DriveTextHandle handle) {
	return (handle && handle->text) ? handle->text : "";
}

static inline DriveTextHandle driveTextAdopt(char* owned) {
	DriveTextHandle handle = (DriveTextHandle)calloc(1, sizeof(*handle));
	if (!handle) {
		free(owned);
		return NULL;
	}
	handle->text = owned;
	return handle;
}

static inline DriveTextHandle driveTextCopy(const char* src, size_t len) {
	char* copy = (char*)malloc(len + 1u);
	if (!copy) { return NULL; }
	if (len > 0u) { memcpy(copy, src, len); }
	copy[len] = '\0';
	return driveTextAdopt(copy);
}

static inline int driveFsyncFd(int descriptor) {
	if (descriptor < 0) {
		errno = EBADF;
		return -1;
	}
#ifdef F_FULLFSYNC
	if (fcntl(descriptor, F_FULLFSYNC) == 0) { return 0; }
#endif
	return fsync(descriptor);
}

static inline int driveSyncDir(const char* dirPath) {
	if (!dirPath || dirPath[0] == '\0') { return -1; }
	int descriptor = open(dirPath, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (descriptor < 0) { return -1; }
	int result = driveFsyncFd(descriptor);
	close(descriptor);
	return result;
}

static inline int driveSyncParentOf(const char* path) {
	if (!path || path[0] == '\0') { return -1; }
	const char* slash = strrchr(path, '/');
	if (!slash) { return driveSyncDir("."); }
	if (slash == path) { return driveSyncDir("/"); }
	size_t dirLen = (size_t)(slash - path);
	char* dir = (char*)malloc(dirLen + 1u);
	if (!dir) { return -1; }
	memcpy(dir, path, dirLen);
	dir[dirLen] = '\0';
	int result = driveSyncDir(dir);
	free(dir);
	return result;
}

// Atomic durable write: creates a unique sibling temp file with explicit mode
// (fchmod before writing), writes all bytes, flushes with F_FULLFSYNC/fsync,
// closes, renames into place, and fsyncs the parent directory.
static inline int driveWriteAtomicDurable(const char* path, const char* content, int mode) {
	if (!path || path[0] == '\0') {
		errno = EINVAL;
		return -1;
	}
	if (!content) { content = ""; }
	const char* slash = strrchr(path, '/');
	const char* base = slash ? (slash + 1) : path;
	size_t dirLen = slash ? (size_t)(slash - path) : 0u;
	char* dir = NULL;
	if (!slash) {
		dir = (char*)malloc(2u);
		if (!dir) { return -1; }
		dir[0] = '.';
		dir[1] = '\0';
	} else if (dirLen == 0u) {
		dir = (char*)malloc(2u);
		if (!dir) { return -1; }
		dir[0] = '/';
		dir[1] = '\0';
	} else {
		dir = (char*)malloc(dirLen + 1u);
		if (!dir) { return -1; }
		memcpy(dir, path, dirLen);
		dir[dirLen] = '\0';
	}

	size_t tmpCap = strlen(dir) + strlen(base) + 64u;
	char* tmpPath = (char*)malloc(tmpCap);
	if (!tmpPath) {
		free(dir);
		return -1;
	}

	int fd = -1;
	unsigned long pid = (unsigned long)getpid();
	static unsigned long seq = 0u;
	for (int attempt = 0; attempt < 128; attempt++) {
		unsigned long ticket = ++seq;
		int writtenName = snprintf(tmpPath, tmpCap, "%s/.%s.tmp.%lu.%lu", dir, base, pid, ticket);
		if (writtenName < 0 || (size_t)writtenName >= tmpCap) {
			free(tmpPath);
			free(dir);
			errno = ENAMETOOLONG;
			return -1;
		}
		fd = open(tmpPath, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, (mode_t)mode);
		if (fd >= 0) { break; }
		if (errno != EEXIST) {
			int saved = errno;
			free(tmpPath);
			free(dir);
			errno = saved;
			return -1;
		}
	}
	if (fd < 0) {
		free(tmpPath);
		free(dir);
		return -1;
	}

	if (fchmod(fd, (mode_t)mode) != 0) {
		int saved = errno;
		close(fd);
		unlink(tmpPath);
		free(tmpPath);
		free(dir);
		errno = saved;
		return -1;
	}

	size_t length = strlen(content);
	size_t done = 0u;
	while (done < length) {
		ssize_t wrote = write(fd, content + done, length - done);
		if (wrote < 0) {
			if (errno == EINTR) { continue; }
			int saved = errno;
			close(fd);
			unlink(tmpPath);
			free(tmpPath);
			free(dir);
			errno = saved;
			return -1;
		}
		done += (size_t)wrote;
	}

	if (driveFsyncFd(fd) != 0) {
		int saved = errno;
		close(fd);
		unlink(tmpPath);
		free(tmpPath);
		free(dir);
		errno = saved;
		return -1;
	}
	if (close(fd) != 0) {
		int saved = errno;
		unlink(tmpPath);
		free(tmpPath);
		free(dir);
		errno = saved;
		return -1;
	}
	if (rename(tmpPath, path) != 0) {
		int saved = errno;
		unlink(tmpPath);
		free(tmpPath);
		free(dir);
		errno = saved;
		return -1;
	}
	int dirRc = driveSyncDir(dir);
	int saved = errno;
	free(tmpPath);
	free(dir);
	errno = saved;
	return dirRc == 0 ? 0 : -1;
}

static inline int driveRemoveDurable(const char* path) {
	if (!path || path[0] == '\0') { return -1; }
	if (unlink(path) != 0) {
		if (errno == ENOENT) { return 0; }
		return -1;
	}
	(void)driveSyncParentOf(path);
	return 0;
}

static inline long long driveStatSize(int descriptor) {
	struct stat status;
	return fstat(descriptor, &status) == 0 ? (long long)status.st_size : -1LL;
}

static inline long long driveStatBlocks(int descriptor) {
	struct stat status;
	return fstat(descriptor, &status) == 0 ? (long long)status.st_blocks : -1LL;
}

static inline int driveStatLinks(int descriptor) {
	struct stat status;
	return fstat(descriptor, &status) == 0 ? (int)status.st_nlink : 0;
}

static inline long long driveStatNumber(int descriptor) {
	struct stat status;
	return fstat(descriptor, &status) == 0 ? (long long)status.st_ino : -1LL;
}

static inline long long driveStatModifiedMs(int descriptor) {
	struct stat status;
	if (fstat(descriptor, &status) != 0) { return -1LL; }
#if defined(__APPLE__)
	return (long long)status.st_mtimespec.tv_sec * 1000LL + (long long)status.st_mtimespec.tv_nsec / 1000000LL;
#else
	return (long long)status.st_mtim.tv_sec * 1000LL + (long long)status.st_mtim.tv_nsec / 1000000LL;
#endif
}

static inline long long driveStatAccessedSec(int descriptor) {
	struct stat status;
	if (fstat(descriptor, &status) != 0) { return -1LL; }
#if defined(__APPLE__)
	return (long long)status.st_atimespec.tv_sec;
#else
	return (long long)status.st_atim.tv_sec;
#endif
}

// Open without following a final symbolic link; `mode` 0 a directory or file
// to look at, 1 a file to read and write, 2 the same, created if missing.
static inline int driveOpen(const char* path, int mode) {
	int flags = O_CLOEXEC | O_NOFOLLOW | (mode == 0 ? O_RDONLY : O_RDWR) | (mode == 2 ? O_CREAT : 0);
	return open(path, flags, 0644);
}

static inline int driveOpenAt(int directory, const char* name, int mode) {
	int flags = O_CLOEXEC | O_NOFOLLOW | (mode == 0 ? O_RDONLY : O_RDWR) | (mode == 2 ? O_CREAT : 0);
	return openat(directory, name, flags, 0644);
}

// Open the file a path descriptor names, for real.
static inline int driveReopen(int descriptor, int writeFlag) {
#if defined(__APPLE__)
	char pathBuf[MAXPATHLEN];
	if (fcntl(descriptor, F_GETPATH, pathBuf) != 0) { return -1; }
	return open(pathBuf, (writeFlag ? O_RDWR : O_RDONLY) | O_CLOEXEC);
#else
	char name[40];
	if (snprintf(name, sizeof(name), "/proc/self/fd/%d", descriptor) >= (int)sizeof(name)) { return -1; }
	return open(name, (writeFlag ? O_RDWR : O_RDONLY) | O_CLOEXEC);
#endif
}

// The same, with the flags the caller asked for (append, truncate, write only).
static inline int driveReopenFlags(int descriptor, int flags) {
#if defined(__APPLE__)
	char pathBuf[MAXPATHLEN];
	if (fcntl(descriptor, F_GETPATH, pathBuf) != 0) { return -1; }
	return open(pathBuf, (flags & ~(O_NOFOLLOW | O_CREAT | O_EXCL)) | O_CLOEXEC);
#else
	char name[40];
	if (snprintf(name, sizeof(name), "/proc/self/fd/%d", descriptor) >= (int)sizeof(name)) { return -1; }
	return open(name, (flags & ~(O_NOFOLLOW | O_CREAT | O_EXCL)) | O_CLOEXEC);
#endif
}

static inline void driveCloseDescriptor(int descriptor) {
	if (descriptor >= 0) { close(descriptor); }
}

// Add one line to the end of a file, creating it (0600) and syncing; 0, or -1.
static inline int driveAppend(const char* path, const char* line) {
	int descriptor = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
	if (descriptor < 0) { return -1; }
	size_t length = strlen(line);
	size_t done = 0u;
	int failed = 0;
	while (done < length) {
		ssize_t wrote = write(descriptor, line + done, length - done);
		if (wrote < 0) {
			if (errno == EINTR) { continue; }
			failed = 1;
			break;
		}
		done += (size_t)wrote;
	}
	if (!failed && driveFsyncFd(descriptor) != 0) { failed = 1; }
	close(descriptor);
	return failed ? -1 : 0;
}

// Read up to `size` bytes at `offset`. Returns NULL (with errno set) on I/O error,
// never masking pread errors as EOF. Genuine EOF returns a valid handle with length < size (or 0).
static inline DriveBufferHandle driveReadAtBytes(int descriptor, int size, long long offset) {
	if (descriptor < 0 || size < 0 || offset < 0LL) {
		errno = descriptor < 0 ? EBADF : EINVAL;
		return NULL;
	}
	DriveBufferHandle handle = (DriveBufferHandle)calloc(1, sizeof(*handle));
	if (!handle) { return NULL; }
	if (size == 0) { return handle; }
	handle->bytes = (unsigned char*)malloc((size_t)size);
	if (!handle->bytes) {
		free(handle);
		return NULL;
	}
	size_t total = 0u;
	while (total < (size_t)size) {
		ssize_t got = pread(descriptor, handle->bytes + total, (size_t)size - total, (off_t)(offset + (long long)total));
		if (got < 0) {
			if (errno == EINTR) { continue; }
			int saved = errno;
			free(handle->bytes);
			free(handle);
			errno = saved;
			return NULL;
		}
		if (got == 0) { break; }
		total += (size_t)got;
	}
	handle->length = total;
	return handle;
}

static inline DriveTextHandle driveAttributeText(int descriptor, const char* name) {
	if (descriptor < 0 || !name) { return driveTextCopy("", 0u); }
	char stackBuf[1024];
#if defined(__APPLE__)
	ssize_t length = fgetxattr(descriptor, name, stackBuf, sizeof(stackBuf) - 1u, 0, 0);
	if (length < 0 && errno == ERANGE) {
		ssize_t needed = fgetxattr(descriptor, name, NULL, 0, 0, 0);
		if (needed <= 0) { return driveTextCopy("", 0u); }
		char* big = (char*)malloc((size_t)needed + 1u);
		if (!big) { return NULL; }
		length = fgetxattr(descriptor, name, big, (size_t)needed, 0, 0);
		if (length < 0) {
			free(big);
			return driveTextCopy("", 0u);
		}
		big[length] = '\0';
		return driveTextAdopt(big);
	}
#else
	ssize_t length = fgetxattr(descriptor, name, stackBuf, sizeof(stackBuf) - 1u);
	if (length < 0 && errno == ERANGE) {
		ssize_t needed = fgetxattr(descriptor, name, NULL, 0);
		if (needed <= 0) { return driveTextCopy("", 0u); }
		char* big = (char*)malloc((size_t)needed + 1u);
		if (!big) { return NULL; }
		length = fgetxattr(descriptor, name, big, (size_t)needed);
		if (length < 0) {
			free(big);
			return driveTextCopy("", 0u);
		}
		big[length] = '\0';
		return driveTextAdopt(big);
	}
#endif
	if (length > 0) { return driveTextCopy(stackBuf, (size_t)length); }
	return driveTextCopy("", 0u);
}

static inline int driveSetAttribute(int descriptor, const char* name, const char* value) {
#if defined(__APPLE__)
	return fsetxattr(descriptor, name, value, strlen(value), 0, 0) != 0 ? -errno : 0;
#else
	return fsetxattr(descriptor, name, value, strlen(value), 0) != 0 ? -errno : 0;
#endif
}

static inline int driveRemoveAttribute(int descriptor, const char* name) {
#if defined(__APPLE__)
	return fremovexattr(descriptor, name, 0) != 0 ? -errno : 0;
#else
	return fremovexattr(descriptor, name) != 0 ? -errno : 0;
#endif
}

static inline int driveResize(int descriptor, long size) { return ftruncate(descriptor, (off_t)size); }

// A moment as this machine's clock shows it, to the minute.
static inline DriveTextHandle driveFormatLocalTime(long long seconds) {
	char buf[64];
	buf[0] = '\0';
	time_t moment = (time_t)seconds;
	struct tm parts;
	if (localtime_r(&moment, &parts) != NULL) {
		strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &parts);
	}
	return driveTextCopy(buf, strlen(buf));
}

static inline long long driveNowSeconds(void) {
	return (long long)time(NULL);
}

static inline int driveLastErrno(void) {
	return errno;
}

static inline bool driveOpenTruncating(int flags) {
	return (flags & O_TRUNC) != 0;
}

static inline bool driveOpenWriting(int flags) {
	return (flags & O_ACCMODE) != O_RDONLY || (flags & O_TRUNC) != 0;
}

static inline int driveErrnoRofs(void) { return EROFS; }
static inline int driveErrnoBusy(void) { return EBUSY; }
static inline int driveErrnoNxio(void) { return ENXIO; }

// Set the modification time and leave the access time alone.
static inline int driveSetModified(int descriptor, long seconds, long nanoseconds) {
	struct timespec times[2];
	times[0].tv_sec = 0;
	times[0].tv_nsec = UTIME_OMIT;
	times[1].tv_sec = (time_t)seconds;
	times[1].tv_nsec = nanoseconds;
	return futimens(descriptor, times);
}

// Set the access time and leave the modification time alone.
static inline int driveSetAccessed(int descriptor, long seconds) {
	struct timespec times[2];
	times[0].tv_sec = (time_t)seconds;
	times[0].tv_nsec = 0;
	times[1].tv_sec = 0;
	times[1].tv_nsec = UTIME_OMIT;
	return futimens(descriptor, times);
}

// Give back all of a file's blocks and mark it not downloaded, only when nothing else has it open.
static inline int driveEvict(int descriptor) {
	struct stat status;
#if defined(__linux__)
	sigset_t sigioSet;
	sigset_t oldMask;
	sigemptyset(&sigioSet);
	sigaddset(&sigioSet, SIGIO);
	if (pthread_sigmask(SIG_BLOCK, &sigioSet, &oldMask) != 0) { return -1; }
	if (fstat(descriptor, &status) != 0 || fcntl(descriptor, F_SETLEASE, F_WRLCK) != 0) {
		pthread_sigmask(SIG_SETMASK, &oldMask, NULL);
		return -1;
	}
	int result = fsetxattr(descriptor, "user.drive.state", "cloud", 5, 0);
	struct timespec times[2] = { status.st_atim, status.st_mtim };
	if (result == 0) { result = ftruncate(descriptor, 0) != 0 || ftruncate(descriptor, status.st_size) != 0 || futimens(descriptor, times) != 0 ? -1 : 0; }
	fcntl(descriptor, F_SETLEASE, F_UNLCK);
	if (!sigismember(&oldMask, SIGIO)) {
		struct timespec zero = { 0, 0 };
		while (sigtimedwait(&sigioSet, NULL, &zero) >= 0) {}
	}
	pthread_sigmask(SIG_SETMASK, &oldMask, NULL);
	return result;
#elif defined(__APPLE__)
	if (fstat(descriptor, &status) != 0 || flock(descriptor, LOCK_EX | LOCK_NB) != 0) { return -1; }
	int result = fsetxattr(descriptor, "user.drive.state", "cloud", 5, 0, 0);
	struct timespec times[2] = { status.st_atimespec, status.st_mtimespec };
	if (result == 0) { result = ftruncate(descriptor, 0) != 0 || ftruncate(descriptor, status.st_size) != 0 || futimens(descriptor, times) != 0 ? -1 : 0; }
	flock(descriptor, LOCK_UN);
	return result;
#else
	(void)descriptor;
	(void)status;
	errno = ENOTSUP;
	return -1;
#endif
}

// Make `target` share `source`'s blocks, where the filesystem can: 0, or -1 with errno.
static inline int driveClone(int target, int source) {
#if defined(__linux__) && defined(FICLONE)
	return ioctl(target, FICLONE, source);
#else
	(void)target;
	(void)source;
	errno = ENOTSUP;
	return -1;
#endif
}

// Let the file's owner write to it. 0, or -1.
static inline int driveOwnerWritable(const char* path) {
	struct stat status;
	if (stat(path, &status) != 0) { return -1; }
	return (status.st_mode & S_IWUSR) != 0 ? 0 : chmod(path, (status.st_mode & 07777) | S_IWUSR);
}

// Take a lock that lasts as long as this process: the descriptor, or -1 when another process holds it.
static inline int driveLock(const char* path) {
	int descriptor = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (descriptor < 0) { return -1; }
	if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
		close(descriptor);
		return -1;
	}
	return descriptor;
}

// Write everything the filesystem holding `path` has pending to its disk. 0, or -1.
static inline int driveSyncVolume(const char* path) {
	int descriptor = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (descriptor < 0) { return -1; }
#if defined(__linux__)
	int result = syncfs(descriptor);
#else
	int result = driveFsyncFd(descriptor);
#endif
	close(descriptor);
	return result;
}

// Bytes free for an ordinary user on the filesystem holding `path`, or -1.
static inline long driveFreeBytes(const char* path) {
	struct statvfs status;
	if (statvfs(path, &status) != 0) { return -1; }
	return (long)((unsigned long long)status.f_bavail * (unsigned long long)status.f_frsize);
}

// Give back the disk blocks of a range; the file keeps its size and reads there find a hole again.
static inline int driveRelease(int descriptor, long offset, long length) {
#if defined(__linux__)
	return fallocate(descriptor, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)offset, (off_t)length);
#elif defined(__APPLE__) && defined(F_PUNCHHOLE)
	struct fpunchhole punch;
	memset(&punch, 0, sizeof(punch));
	punch.fp_offset = (off_t)offset;
	punch.fp_length = (off_t)length;
	return fcntl(descriptor, F_PUNCHHOLE, &punch);
#else
	(void)descriptor;
	(void)offset;
	(void)length;
	errno = ENOTSUP;
	return -1;
#endif
}

// Where the next data (`hole` 0) or hole (1) starts at or after `offset`:
// the offset, or -1 when there is none before the end.
static inline long driveSeek(int descriptor, long offset, int hole) {
	off_t found = lseek(descriptor, (off_t)offset, hole ? SEEK_HOLE : SEEK_DATA);
	return found < 0 ? -1 : (long)found;
}

// Copy `length` bytes from `sourceOffset` in `source` to `targetOffset` in `target`.
static inline int driveCopyRange(int target, long targetOffset, int source, long sourceOffset, long length) {
	unsigned char buffer[65536];
	long done = 0;
	while (done < length) {
		size_t want = (size_t)(length - done < (long)sizeof(buffer) ? length - done : (long)sizeof(buffer));
		ssize_t got = pread(source, buffer, want, (off_t)(sourceOffset + done));
		if (got < 0) {
			if (errno == EINTR) { continue; }
			return -1;
		}
		if (got == 0) {
			errno = EIO;
			return -1;
		}
		ssize_t written = 0;
		while (written < got) {
			ssize_t put = pwrite(target, buffer + written, (size_t)(got - written), (off_t)(targetOffset + done + written));
			if (put < 0) {
				if (errno == EINTR) { continue; }
				return -1;
			}
			written += put;
		}
		done += got;
	}
	return 0;
}

// Copy `length` bytes from the start of `source` to `offset` in `target`.
static inline int driveCopyInto(int target, long offset, int source, long length) {
	return driveCopyRange(target, offset, source, 0L, length);
}

// Read a file to full EOF, growing the buffer dynamically (never truncating at 8192 bytes).
// Returns NULL (preserving errno) on open or read error instead of masking errors as EOF.
static inline DriveBufferHandle driveReadAllBytes(const char* path) {
	if (!path) {
		errno = EINVAL;
		return NULL;
	}
	int descriptor = open(path, O_RDONLY | O_CLOEXEC);
	if (descriptor < 0) { return NULL; }
	DriveBufferHandle handle = (DriveBufferHandle)calloc(1, sizeof(*handle));
	if (!handle) {
		close(descriptor);
		return NULL;
	}
	size_t capacity = 8192u;
	const size_t maxBytes = 128u * 1024u * 1024u;
	handle->bytes = (unsigned char*)malloc(capacity);
	if (!handle->bytes) {
		free(handle);
		close(descriptor);
		return NULL;
	}
	while (1) {
		if (handle->length == capacity) {
			if (capacity >= maxBytes) {
				close(descriptor);
				free(handle->bytes);
				free(handle);
				errno = EFBIG;
				return NULL;
			}
			size_t nextCapacity = capacity * 2u;
			if (nextCapacity > maxBytes) { nextCapacity = maxBytes; }
			unsigned char* grown = (unsigned char*)realloc(handle->bytes, nextCapacity);
			if (!grown) {
				int saved = errno;
				close(descriptor);
				free(handle->bytes);
				free(handle);
				errno = saved;
				return NULL;
			}
			handle->bytes = grown;
			capacity = nextCapacity;
		}
		ssize_t got = read(descriptor, handle->bytes + handle->length, capacity - handle->length);
		if (got < 0) {
			if (errno == EINTR) { continue; }
			int saved = errno;
			close(descriptor);
			free(handle->bytes);
			free(handle);
			errno = saved;
			return NULL;
		}
		if (got == 0) { break; }
		handle->length += (size_t)got;
	}
	close(descriptor);
	return handle;
}

// Executable path for a process id: `proc_pidpath()` on macOS, `/proc/<pid>/exe` on Linux.
static inline DriveTextHandle driveProcessPath(int pid) {
	if (pid <= 0) { return driveTextCopy("", 0u); }
#if defined(__APPLE__)
	char pathBuf[PROC_PIDPATHINFO_MAXSIZE];
	int length = proc_pidpath(pid, pathBuf, (uint32_t)sizeof(pathBuf));
	if (length <= 0) { return driveTextCopy("", 0u); }
	return driveTextCopy(pathBuf, (size_t)length);
#elif defined(__linux__)
	char linkPath[64];
	char pathBuf[4096];
	if (snprintf(linkPath, sizeof(linkPath), "/proc/%d/exe", pid) >= (int)sizeof(linkPath)) {
		return driveTextCopy("", 0u);
	}
	ssize_t length = readlink(linkPath, pathBuf, sizeof(pathBuf) - 1u);
	if (length <= 0) { return driveTextCopy("", 0u); }
	return driveTextCopy(pathBuf, (size_t)length);
#else
	return driveTextCopy("", 0u);
#endif
}

// Process argv bytes separated by NUL bytes (matching `/proc/<pid>/cmdline`).
static inline DriveBufferHandle driveProcessArguments(int pid) {
	if (pid <= 0) { return NULL; }
#if defined(__linux__)
	char path[64];
	if (snprintf(path, sizeof(path), "/proc/%d/cmdline", pid) >= (int)sizeof(path)) { return NULL; }
	return driveReadAllBytes(path);
#elif defined(__APPLE__)
	int mib[3] = { CTL_KERN, KERN_PROCARGS2, pid };
	size_t size = 0u;
	if (sysctl(mib, 3, NULL, &size, NULL, 0) != 0 || size < sizeof(int)) { return NULL; }
	size += 256u;
	unsigned char* raw = (unsigned char*)malloc(size);
	if (!raw) { return NULL; }
	if (sysctl(mib, 3, raw, &size, NULL, 0) != 0 || size < sizeof(int)) {
		free(raw);
		return NULL;
	}
	int argc = 0;
	memcpy(&argc, raw, sizeof(int));
	if (argc <= 0 || argc > 4096) {
		free(raw);
		return NULL;
	}
	size_t pos = sizeof(int);
	// Skip exec_path string and trailing NUL padding before argv[0].
	while (pos < size && raw[pos] != '\0') { pos++; }
	while (pos < size && raw[pos] == '\0') { pos++; }
	size_t argStart = pos;
	int found = 0;
	while (pos < size && found < argc) {
		while (pos < size && raw[pos] != '\0') { pos++; }
		if (pos < size) {
			pos++;
			found++;
		}
	}
	size_t argLen = pos > argStart ? (pos - argStart) : 0u;
	DriveBufferHandle handle = (DriveBufferHandle)calloc(1, sizeof(*handle));
	if (!handle) {
		free(raw);
		return NULL;
	}
	if (argLen > 0u) {
		handle->bytes = (unsigned char*)malloc(argLen);
		if (!handle->bytes) {
			free(handle);
			free(raw);
			return NULL;
		}
		memcpy(handle->bytes, raw + argStart, argLen);
		handle->length = argLen;
	}
	free(raw);
	return handle;
#else
	return NULL;
#endif
}

static inline DriveTextHandle driveNormalizeNfc(const char* text) {
	char* normalized = driveUnicodeNormalizeNfc(text);
	if (!normalized) { return NULL; }
	return driveTextAdopt(normalized);
}

// A directory's entries with their kinds, as the directory itself gives them: for each, one character (d
// a folder, l a link, f anything else), the name and a zero byte.
static inline DriveBufferHandle driveListKinds(const char* path, int foldersOnly) {
	DIR* directory = opendir(path);
	if (!directory) { return NULL; }
	DriveBufferHandle handle = (DriveBufferHandle)calloc(1, sizeof(*handle));
	size_t capacity = 0u;
	struct dirent* entry;
	while (handle && (entry = readdir(directory)) != NULL) {
		const char* name = entry->d_name;
		if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) { continue; }
		char kind = entry->d_type == DT_DIR ? 'd' : entry->d_type == DT_LNK ? 'l' : 'f';
		if (entry->d_type == DT_UNKNOWN) {
			struct stat found;
			if (fstatat(dirfd(directory), name, &found, AT_SYMLINK_NOFOLLOW) == 0) { kind = S_ISDIR(found.st_mode) ? 'd' : S_ISLNK(found.st_mode) ? 'l' : 'f'; }
		}
		if (foldersOnly && kind != 'd') { continue; }
		size_t need = strlen(name) + 2u;
		if (handle->length + need > capacity) {
			capacity = (capacity + need) * 2u;
			unsigned char* grown = (unsigned char*)realloc(handle->bytes, capacity);
			if (!grown) {
				free(handle->bytes);
				free(handle);
				handle = NULL;
				break;
			}
			handle->bytes = grown;
		}
		handle->bytes[handle->length] = (unsigned char)kind;
		memcpy(handle->bytes + handle->length + 1u, name, need - 1u);
		handle->length += need;
	}
	closedir(directory);
	return handle;
}

// How many entries a directory has; -1 when it cannot be read.
static inline long long driveCountEntries(const char* path) {
	DIR* directory = opendir(path);
	if (!directory) { return -1; }
	long long count = 0;
	struct dirent* entry;
	while ((entry = readdir(directory)) != NULL) {
		const char* name = entry->d_name;
		if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) { continue; }
		count++;
	}
	closedir(directory);
	return count;
}

static inline int driveLink(const char* existing, const char* created) { return link(existing, created); }

static inline int driveRename(const char* from, const char* to) { return rename(from, to); }

static inline int driveRemove(const char* path) { return unlink(path); }

static inline int driveRemoveDirectory(const char* path) { return rmdir(path); }

static inline int driveSynchronize(int descriptor) { return driveFsyncFd(descriptor); }
