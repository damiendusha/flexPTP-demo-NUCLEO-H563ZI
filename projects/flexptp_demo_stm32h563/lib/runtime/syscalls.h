#ifndef RUNTIME_SYSCALLS_H
#define RUNTIME_SYSCALLS_H

/* newlib's system-call hooks, declared as newlib's own headers declare them (sys/unistd.h,
 * sys/stat.h, sys/times.h, sys/wait.h, sys/_default_fcntl.h). Those declarations sit under
 * _LIBC, for newlib's own build, so a port defining the hooks had nothing to check them against
 * -- and syscall.c, ST's template, had drifted: char * for const char * or const void *, int for
 * size_t, clock_t and off_t. All the same width on this target, so nothing went wrong at run
 * time; declared once here, a definition that disagrees with what libc calls does not compile. */

#include <stddef.h>
#include <sys/types.h>
#include <unistd.h> /* _exit, the one hook newlib declares publicly */

struct stat;
struct tms;

int _close(int fildes);
int _execve(const char *path, char *const argv[], char *const envp[]);
pid_t _fork(void);
int _fstat(int fd, struct stat *sbuf);
pid_t _getpid(void);
int _isatty(int fildes);
int _kill(int pid, int sig); /* newlib declares no _kill at all; this is libnosys's signature */
int _link(const char *path1, const char *path2);
_off_t _lseek(int fildes, _off_t offset, int whence);
int _open(const char *path, int flags, ...);
_ssize_t _read(int fd, void *buf, size_t nbyte);
void *_sbrk(ptrdiff_t incr);
int _stat(const char *path, struct stat *sbuf);
clock_t _times(struct tms *buf);
int _unlink(const char *path);
pid_t _wait(int *status);
_ssize_t _write(int fd, const void *buf, size_t nbyte);

void initialise_monitor_handles(void); /* semihosting's entry point; a no-op here */

#endif /* RUNTIME_SYSCALLS_H */
