#ifndef HONGUO_IKERNEL_ROOT_H
#define HONGUO_IKERNEL_ROOT_H

#ifdef __cplusplus
extern "C" {
#endif

#define HONGUO_GUEST_PROGRAM "/bin/honguo"
#define HONGUO_GUEST_ARGUMENT "Honguo ikernel"
#define HONGUO_GUEST_EXIT 42

// root must be a new private directory. Returns zero or an errno.
int honguo_make_test_root(const char *root);

#ifdef __cplusplus
}
#endif
#endif
