#define _GNU_SOURCE
#include "confine.h"
#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define READS (LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR)
#define WRITES (LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR | \
                LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM)
#define ON_FILES (LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_EXECUTE)

static void allow(int rules, const char *path, guint64 access) {
  struct stat st;
  int fd = open(path, O_PATH | O_CLOEXEC);
  if (fd < 0) return;
  if (!fstat(fd, &st) && !S_ISDIR(st.st_mode)) access &= ON_FILES;
  struct landlock_path_beneath_attr a = {.allowed_access = access, .parent_fd = fd};
  syscall(SYS_landlock_add_rule, rules, LANDLOCK_RULE_PATH_BENEATH, &a, 0);
  close(fd);
}

static void files(const char *const *writable, const char *only) {
  struct landlock_ruleset_attr r = {.handled_access_fs = WRITES | LANDLOCK_ACCESS_FS_EXECUTE | (only ? READS : 0)};
  if (syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION) < 1) return;
  int rules = syscall(SYS_landlock_create_ruleset, &r, sizeof r, 0);
  if (rules < 0) return;
  for (; writable && *writable; writable++) allow(rules, *writable, (WRITES | (only ? READS : 0)) & r.handled_access_fs);
  allow(rules, "/dev/null", LANDLOCK_ACCESS_FS_WRITE_FILE | (only ? READS : 0));
  if (only) {
    const char *home = g_get_home_dir();
    GDir *d = g_dir_open("/", 0, NULL);
    for (const char *n; d && (n = g_dir_read_name(d));) {
      char *p = g_strconcat("/", n, NULL);
      gsize l = strlen(p);
      if (strcmp(n, "home") && strcmp(n, "root") && strcmp(n, "mnt") && strcmp(n, "media") && strcmp(n, "run") && strcmp(n, "tmp") && !(g_str_has_prefix(home, p) && (home[l] == '/' || !home[l]))) allow(rules, p, READS);
      g_free(p);
    }
    if (d) g_dir_close(d);
    char *own[] = {g_build_filename(g_get_user_config_dir(), "docs", NULL), g_build_filename(g_get_user_config_dir(), "gtk-3.0", NULL), g_build_filename(g_get_user_config_dir(), "fontconfig", NULL),
                   g_build_filename(g_get_user_cache_dir(), "fontconfig", NULL), g_build_filename(g_get_user_data_dir(), "fonts", NULL), g_build_filename(home, ".fonts", NULL),
                   g_build_filename(g_get_user_data_dir(), "icons", NULL), g_build_filename(g_get_user_data_dir(), "themes", NULL)};
    for (guint i = 0; i < G_N_ELEMENTS(own); i++) { allow(rules, own[i], READS); g_free(own[i]); }
    allow(rules, "/proc/self/exe", READS);
    allow(rules, only, READS);
  }
  syscall(SYS_landlock_restrict_self, rules, 0);
  close(rules);
}

#if defined(__x86_64__)
#define ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define ARCH AUDIT_ARCH_AARCH64
#endif

static void calls(void) {
#ifdef ARCH
  static const int no[] = {SYS_socket, SYS_connect, SYS_bind, SYS_listen, SYS_accept4, SYS_execve, SYS_execveat, SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev, SYS_bpf, SYS_perf_event_open,
                           SYS_userfaultfd, SYS_io_uring_setup, SYS_io_uring_enter, SYS_io_uring_register, SYS_mount, SYS_umount2, SYS_pivot_root, SYS_unshare, SYS_setns, SYS_keyctl, SYS_add_key, SYS_request_key,
                           SYS_init_module, SYS_finit_module, SYS_kexec_load, SYS_open_by_handle_at, SYS_pidfd_getfd, SYS_tkill};
  GArray *p = g_array_new(FALSE, FALSE, sizeof(struct sock_filter));
#define ADD(...) do { struct sock_filter f_ = __VA_ARGS__; g_array_append_val(p, f_); } while (0)
  ADD(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)));
  ADD(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0));
  ADD(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
  ADD(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)));
#ifdef __x86_64__
  ADD(BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1));
  ADD(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
#endif
  for (guint i = 0; i < G_N_ELEMENTS(no); i++) {
    ADD(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (guint32)no[i], 0, 1));
    ADD(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
  }
  ADD(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
#undef ADD
  struct sock_fprog prog = {p->len, (struct sock_filter *)p->data};
  syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &prog);
  g_array_free(p, TRUE);
#endif
}

void od_confine(const char *const *writable, const char *only) {
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return;
  files(writable, only);
  calls();
}
#else
void od_confine(const char *const *writable, const char *only) {}
#endif
