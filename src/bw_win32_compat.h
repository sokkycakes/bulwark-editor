/* Bulwark Editor - Windows (MinGW-w64) POSIX compatibility shim.
 * Force-included via -include when targeting WIN32. ISC licence. */
#ifndef BW_WIN32_COMPAT_H
#define BW_WIN32_COMPAT_H

#ifdef _WIN32

#ifndef BW_NO_DLOPEN
#define BW_NO_DLOPEN 1
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <direct.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef interface
#undef interface
#endif
#ifdef rad1
#undef rad1
#endif
#ifdef rad2
#undef rad2
#endif
#ifdef grp1
#undef grp1
#endif
#ifdef grp2
#undef grp2
#endif
#ifdef TEXT
#undef TEXT
#endif

#ifndef _SC_NPROCESSORS_ONLN
#define _SC_NPROCESSORS_ONLN 84
#endif

static inline long bw_win32_sysconf(int name)
{
	if (name == _SC_NPROCESSORS_ONLN) {
		SYSTEM_INFO si;
		GetSystemInfo(&si);
		return si.dwNumberOfProcessors > 0 ? (long)si.dwNumberOfProcessors : 1;
	}
	return -1;
}
#define sysconf bw_win32_sysconf

static inline void bw_win32_norm_slashes(char *s)
{
	if (!s) {
		return;
	}
	for (; *s; s++) {
		if (*s == '\\') {
			*s = '/';
		}
	}
}

static inline int bw_win32_mkdir(const char *path, int mode)
{
	(void)mode;
	return _mkdir(path);
}
#ifdef mkdir
#undef mkdir
#endif
#define mkdir(p, m) bw_win32_mkdir((p), (m))

static inline ssize_t bw_win32_readlink(const char *path, char *buf, size_t bufsiz)
{
	if (!path || !buf || bufsiz == 0) {
		return -1;
	}
	if (strcmp(path, "/proc/self/exe") == 0) {
		DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)bufsiz);
		if (n == 0 || n >= bufsiz) {
			return -1;
		}
		bw_win32_norm_slashes(buf);
		return (ssize_t)n;
	}
	return -1;
}
#define readlink bw_win32_readlink

static inline char *bw_win32_realpath(const char *path, char *resolved)
{
	if (!path || !*path) {
		return NULL;
	}
	if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
		return NULL;
	}
	char *r = _fullpath(resolved, path, 4096);
	if (r) {
		bw_win32_norm_slashes(r);
	}
	return r;
}
#define realpath bw_win32_realpath

#endif /* _WIN32 */
#endif /* BW_WIN32_COMPAT_H */
