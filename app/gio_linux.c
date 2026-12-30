// Runtime-loaded GLib/GIO interactive mount helper for Explorer on Linux.
// Uses dlopen("libgio-2.0.so.0") with pure C ABI signatures so Blodo keeps zero
// link-time GLib/GTK dependencies while supporting structured GMountOperation
// password and host-key verification callbacks.
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// GLib / GIO ABI constants (verified against glib-2.0 gioenums.h).
typedef uint32_t GQuark;
typedef int gboolean;
typedef struct {
    GQuark domain;
    int32_t code;
    char *message;
} GError;

enum {
    G_ASK_PASSWORD_NEED_PASSWORD       = 1 << 0,
    G_ASK_PASSWORD_NEED_USERNAME       = 1 << 1,
    G_ASK_PASSWORD_NEED_DOMAIN         = 1 << 2,
    G_ASK_PASSWORD_SAVING_SUPPORTED    = 1 << 3,
    G_ASK_PASSWORD_ANONYMOUS_SUPPORTED = 1 << 4,
    G_ASK_PASSWORD_TCRYPT              = 1 << 5,
};

enum {
    G_PASSWORD_SAVE_NEVER       = 0,
    G_PASSWORD_SAVE_FOR_SESSION = 1,
    G_PASSWORD_SAVE_PERMANENTLY = 2,
};

enum {
    G_MOUNT_OPERATION_HANDLED   = 0,
    G_MOUNT_OPERATION_ABORTED   = 1,
    G_MOUNT_OPERATION_UNHANDLED = 2,
};

enum {
    G_IO_ERROR_FAILED              = 0,
    G_IO_ERROR_NOT_FOUND           = 1,
    G_IO_ERROR_PERMISSION_DENIED   = 14,
    G_IO_ERROR_NOT_SUPPORTED       = 15,
    G_IO_ERROR_ALREADY_MOUNTED     = 17,
    G_IO_ERROR_CANCELLED           = 19,
    G_IO_ERROR_TIMED_OUT           = 24,
    G_IO_ERROR_BUSY                = 26,
    G_IO_ERROR_HOST_NOT_FOUND      = 28,
    G_IO_ERROR_FAILED_HANDLED      = 30,
    G_IO_ERROR_HOST_UNREACHABLE    = 37,
    G_IO_ERROR_NETWORK_UNREACHABLE = 38,
    G_IO_ERROR_CONNECTION_REFUSED  = 39,
};

// States returned by blood_gio_poll().
enum {
    GIO_ST_RUNNING      = 0,
    GIO_ST_ASK_PASSWORD = 1,
    GIO_ST_ASK_QUESTION = 2,
    GIO_ST_DONE         = 3,
};

// Result codes returned by blood_gio_result_code().
enum {
    GIO_RES_OK            = 0,
    GIO_RES_ALREADY       = 1,
    GIO_RES_CANCELLED     = 2,
    GIO_RES_AUTH_REQUIRED = 3,
    GIO_RES_UNSUPPORTED   = 4,
    GIO_RES_NO_FUSE       = 5,
    GIO_RES_TIMED_OUT     = 6,
    GIO_RES_UNREACHABLE   = 7,
    GIO_RES_FAILED        = 8,
};

// Text field selectors for blood_gio_read_text().
enum {
    GIO_TXT_MESSAGE        = 0,
    GIO_TXT_DEFAULT_USER   = 1,
    GIO_TXT_DEFAULT_DOMAIN = 2,
    GIO_TXT_LOCAL_PATH     = 3,
    GIO_TXT_ERROR_MESSAGE  = 4,
    GIO_TXT_CHOICE_BASE    = 100,
};

#define GIO_MAX_URI      4096
#define GIO_MAX_MSG      4096
#define GIO_MAX_FIELD    512
#define GIO_MAX_PATH     4096
#define GIO_MAX_CHOICES  8
#define GIO_MAX_PROMPTS  6
#define GIO_NET_TIMEOUT  20

typedef void (*GAsyncReadyCallback)(void *source, void *res, void *user_data);
typedef gboolean (*GSourceFunc)(void *user_data);
typedef void (*GCallback)(void);
typedef void (*GClosureNotify)(void *data, void *closure);

typedef struct {
    void (*g_free)(void *mem);
    void (*g_error_free)(GError *err);
    void *(*g_main_context_new)(void);
    void *(*g_main_context_ref)(void *ctx);
    void (*g_main_context_unref)(void *ctx);
    gboolean (*g_main_context_iteration)(void *ctx, gboolean may_block);
    void (*g_main_context_push_thread_default)(void *ctx);
    void (*g_main_context_pop_thread_default)(void *ctx);
    void *(*g_main_loop_new)(void *ctx, gboolean is_running);
    void (*g_main_loop_run)(void *loop);
    void (*g_main_loop_quit)(void *loop);
    void (*g_main_loop_unref)(void *loop);
    void *(*g_idle_source_new)(void);
    void *(*g_timeout_source_new)(uint32_t interval_ms);
    void (*g_source_set_callback)(void *source, GSourceFunc func, void *data, void (*notify)(void *));
    uint32_t (*g_source_attach)(void *source, void *ctx);
    void (*g_source_destroy)(void *source);
    void (*g_source_unref)(void *source);

    void (*g_object_unref)(void *obj);
    unsigned long (*g_signal_connect_data)(void *instance, const char *signal, GCallback handler,
                                           void *data, GClosureNotify destroy_data, int connect_flags);
    void (*g_signal_stop_emission_by_name)(void *instance, const char *detailed_signal);
    void (*g_signal_emit_by_name)(void *instance, const char *detailed_signal, ...);

    GQuark (*g_io_error_quark)(void);
    void *(*g_file_new_for_uri)(const char *uri);
    void *(*g_file_new_for_path)(const char *path);
    gboolean (*g_file_has_uri_scheme)(void *file, const char *scheme);
    void *(*g_file_enumerate_children)(void *file, const char *attrs, int flags, void *cancel, GError **err);
    void *(*g_file_enumerator_next_file)(void *enumerator, void *cancel, GError **err);
    const char *(*g_file_info_get_name)(void *info);
    int (*g_file_info_get_file_type)(void *info);
    gboolean (*g_file_info_has_attribute)(void *info, const char *attr);
    uint64_t (*g_file_info_get_attribute_uint64)(void *info, const char *attr);
    gboolean (*g_file_info_get_attribute_boolean)(void *info, const char *attr);
    char *(*g_file_get_path)(void *file);
    void (*g_file_mount_enclosing_volume)(void *loc, int flags, void *mount_op, void *cancellable,
                                          GAsyncReadyCallback cb, void *user_data);
    gboolean (*g_file_mount_enclosing_volume_finish)(void *loc, void *res, GError **err);
    void *(*g_mount_operation_new)(void);
    void (*g_mount_operation_set_username)(void *op, const char *username);
    void (*g_mount_operation_set_password)(void *op, const char *password);
    void (*g_mount_operation_set_domain)(void *op, const char *domain);
    void (*g_mount_operation_set_anonymous)(void *op, gboolean anonymous);
    void (*g_mount_operation_set_password_save)(void *op, int save);
    int (*g_mount_operation_get_choice)(void *op);
    void (*g_mount_operation_set_choice)(void *op, int choice);
    void (*g_mount_operation_reply)(void *op, int result);
    void *(*g_cancellable_new)(void);
    void (*g_cancellable_cancel)(void *cancellable);
} GioApi;

static GioApi g_api;
static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static int g_api_ready = 0;

static void gio_load_once(void) {
    void *h_glib = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    void *h_gobj = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    void *h_gio  = dlopen("libgio-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!h_glib || !h_gobj || !h_gio) return;

#define LOAD_SYM(handle, name) do { \
    void *p = dlsym((handle), #name); \
    if (!p) return; \
    memcpy(&g_api.name, &p, sizeof(p)); \
} while (0)

    LOAD_SYM(h_glib, g_free);
    LOAD_SYM(h_glib, g_error_free);
    LOAD_SYM(h_glib, g_main_context_new);
    LOAD_SYM(h_glib, g_main_context_ref);
    LOAD_SYM(h_glib, g_main_context_unref);
    LOAD_SYM(h_glib, g_main_context_iteration);
    LOAD_SYM(h_glib, g_main_context_push_thread_default);
    LOAD_SYM(h_glib, g_main_context_pop_thread_default);
    LOAD_SYM(h_glib, g_main_loop_new);
    LOAD_SYM(h_glib, g_main_loop_run);
    LOAD_SYM(h_glib, g_main_loop_quit);
    LOAD_SYM(h_glib, g_main_loop_unref);
    LOAD_SYM(h_glib, g_idle_source_new);
    LOAD_SYM(h_glib, g_timeout_source_new);
    LOAD_SYM(h_glib, g_source_set_callback);
    LOAD_SYM(h_glib, g_source_attach);
    LOAD_SYM(h_glib, g_source_destroy);
    LOAD_SYM(h_glib, g_source_unref);

    LOAD_SYM(h_gobj, g_object_unref);
    LOAD_SYM(h_gobj, g_signal_connect_data);
    LOAD_SYM(h_gobj, g_signal_stop_emission_by_name);
    LOAD_SYM(h_gobj, g_signal_emit_by_name);

    LOAD_SYM(h_gio, g_io_error_quark);
    LOAD_SYM(h_gio, g_file_new_for_uri);
    LOAD_SYM(h_gio, g_file_new_for_path);
    LOAD_SYM(h_gio, g_file_has_uri_scheme);
    LOAD_SYM(h_gio, g_file_enumerate_children);
    LOAD_SYM(h_gio, g_file_enumerator_next_file);
    LOAD_SYM(h_gio, g_file_info_get_name);
    LOAD_SYM(h_gio, g_file_info_get_file_type);
    LOAD_SYM(h_gio, g_file_info_has_attribute);
    LOAD_SYM(h_gio, g_file_info_get_attribute_uint64);
    LOAD_SYM(h_gio, g_file_info_get_attribute_boolean);
    LOAD_SYM(h_gio, g_file_get_path);
    LOAD_SYM(h_gio, g_file_mount_enclosing_volume);
    LOAD_SYM(h_gio, g_file_mount_enclosing_volume_finish);
    LOAD_SYM(h_gio, g_mount_operation_new);
    LOAD_SYM(h_gio, g_mount_operation_set_username);
    LOAD_SYM(h_gio, g_mount_operation_set_password);
    LOAD_SYM(h_gio, g_mount_operation_set_domain);
    LOAD_SYM(h_gio, g_mount_operation_set_anonymous);
    LOAD_SYM(h_gio, g_mount_operation_set_password_save);
    LOAD_SYM(h_gio, g_mount_operation_get_choice);
    LOAD_SYM(h_gio, g_mount_operation_set_choice);
    LOAD_SYM(h_gio, g_mount_operation_reply);
    LOAD_SYM(h_gio, g_cancellable_new);
    LOAD_SYM(h_gio, g_cancellable_cancel);

#undef LOAD_SYM
    g_api_ready = 1;
}

static size_t copy_cstr(char *dst, size_t cap, const char *src) {
    if (cap == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t n = strnlen(src, cap - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

static int has_nul(const uint8_t *src, size_t len) {
    if (!src) return 0;
    for (size_t i = 0; i < len; i++) {
        if (src[i] == 0) return 1;
    }
    return 0;
}

static size_t copy_bytes_z(char *dst, size_t cap, const uint8_t *src, size_t len) {
    if (cap == 0) return 0;
    if (!src || len == 0) {
        dst[0] = '\0';
        return 0;
    }
    size_t n = len < cap - 1 ? len : cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

// Whether the share holding `path` is still listed in its GVfs FUSE root. GIO remembers the FUSE path
// of every location it once mounted and nothing here runs the main context that would clear it, so
// `g_file_get_path` keeps naming shares that are gone. Listing the root never contacts a server.
// Paths outside a GVfs root are taken as they are.
static int gio_share_live(const char *path) {
    const char *g1 = strstr(path, "/gvfs/");
    const char *g2 = strstr(path, "/.gvfs/");
    const char *root_end = NULL;
    size_t skip = 0;
    if (g1 && (!g2 || g1 < g2)) {
        root_end = g1;
        skip = sizeof("/gvfs/") - 1;
    } else if (g2) {
        root_end = g2;
        skip = sizeof("/.gvfs/") - 1;
    }
    if (!root_end) return 1;
    size_t root_len = (size_t)(root_end - path) + skip;
    const char *share = path + root_len;
    size_t share_len = strcspn(share, "/");
    char root[GIO_MAX_PATH];
    if (share_len == 0 || root_len >= sizeof(root)) return 0;
    if ((share_len == 1 && share[0] == '.') || (share_len == 2 && share[0] == '.' && share[1] == '.')) return 0;
    memcpy(root, path, root_len);
    root[root_len] = '\0';

    DIR *d = opendir(root);
    if (!d) return 0;
    int live = 0;
    struct dirent *e;
    while (!live && (e = readdir(d)) != NULL) {
        live = strlen(e->d_name) == share_len && memcmp(e->d_name, share, share_len) == 0;
    }
    closedir(d);
    return live;
}

typedef struct {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cond;
    int refcount;
    int thread_exited;
    uint32_t stall_ms;
    int stall_post_done;
    int test_prompt_mode;
    int test_expected_choice;
    int test_reply_count;

    void *cancellable;
    void *ctx;
    void *op;
    void *loop;
    int loop_active;
    int pending_prompt;
    int reply_scheduled;

    char uri[GIO_MAX_URI + 1];

    int state;
    int result_code;
    int cancelled;
    int aborted;
    int timed_out;
    int net_ticks;
    int prompt_rounds;

    // Current prompt data (valid when state == ASK_PASSWORD or ASK_QUESTION).
    uint32_t prompt_flags;
    char message[GIO_MAX_MSG];
    char default_user[GIO_MAX_FIELD];
    char default_domain[GIO_MAX_FIELD];
    int choice_count;
    char choices[GIO_MAX_CHOICES][GIO_MAX_FIELD];

    // Pending reply from Blood UI.
    int reply_ready;
    int reply_abort;
    int reply_anonymous;
    int reply_save;
    int reply_choice;
    char reply_user[GIO_MAX_FIELD];
    char reply_domain[GIO_MAX_FIELD];
    char reply_password[GIO_MAX_FIELD];

    // Terminal output (valid when state == DONE).
    char local_path[GIO_MAX_PATH];
    char error_msg[GIO_MAX_MSG];
} GioSession;

// Releases one reference to `s` (held by caller handle and by worker thread).
// Destroys resources and scrubs buffers once both sides are done.
static void gio_session_unref(GioSession *s) {
    int destroy = 0;
    pthread_mutex_lock(&s->mu);
    s->refcount--;
    if (s->refcount == 0) destroy = 1;
    pthread_mutex_unlock(&s->mu);
    if (!destroy) return;

    if (s->cancellable && g_api_ready) {
        g_api.g_object_unref(s->cancellable);
    }
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    explicit_bzero(s->reply_user, sizeof(s->reply_user));
    explicit_bzero(s->reply_domain, sizeof(s->reply_domain));
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->mu);
    free(s);
}

static gboolean on_net_tick(void *user_data) {
    GioSession *s = (GioSession *)user_data;
    int do_cancel = 0;
    pthread_mutex_lock(&s->mu);
    if (s->state == GIO_ST_RUNNING && !s->cancelled) {
        s->net_ticks++;
        if (s->net_ticks >= GIO_NET_TIMEOUT) {
            s->timed_out = 1;
            do_cancel = 1;
        }
    }
    pthread_mutex_unlock(&s->mu);
    if (do_cancel) {
        g_api.g_cancellable_cancel(s->cancellable);
        return 0;
    }
    return 1;
}

static void on_source_unref(void *user_data) {
    gio_session_unref((GioSession *)user_data);
}

static gboolean on_deliver_reply(void *user_data) {
    GioSession *s = (GioSession *)user_data;
    pthread_mutex_lock(&s->mu);
    s->reply_scheduled = 0;

    int prompt = s->pending_prompt;
    if (prompt == 0 || !s->op || s->aborted) {
        explicit_bzero(s->reply_password, sizeof(s->reply_password));
        pthread_mutex_unlock(&s->mu);
        return 0;
    }

    if (s->cancelled || (s->reply_ready && s->reply_abort)) {
        s->pending_prompt = 0;
        s->reply_ready = 0;
        explicit_bzero(s->reply_password, sizeof(s->reply_password));
        if (s->state == GIO_ST_ASK_PASSWORD || s->state == GIO_ST_ASK_QUESTION) {
            s->state = GIO_ST_RUNNING;
            pthread_cond_broadcast(&s->cond);
        }
        void *op = s->op;
        pthread_mutex_unlock(&s->mu);
        g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
        return 0;
    }

    if (!s->reply_ready) {
        pthread_mutex_unlock(&s->mu);
        return 0;
    }

    if (prompt == GIO_ST_ASK_PASSWORD) {
        uint32_t flags = s->prompt_flags;
        int anon = s->reply_anonymous;
        int save = s->reply_save;
        char user[GIO_MAX_FIELD];
        char domain[GIO_MAX_FIELD];
        char pass[GIO_MAX_FIELD];
        copy_cstr(user, sizeof(user), s->reply_user);
        copy_cstr(domain, sizeof(domain), s->reply_domain);
        copy_cstr(pass, sizeof(pass), s->reply_password);
        explicit_bzero(s->reply_password, sizeof(s->reply_password));
        s->pending_prompt = 0;
        s->reply_ready = 0;
        s->net_ticks = 0;
        if (s->state == GIO_ST_ASK_PASSWORD) {
            s->state = GIO_ST_RUNNING;
            pthread_cond_broadcast(&s->cond);
        }
        void *op = s->op;
        pthread_mutex_unlock(&s->mu);

        if (anon && (flags & G_ASK_PASSWORD_ANONYMOUS_SUPPORTED) != 0) {
            g_api.g_mount_operation_set_anonymous(op, 1);
        } else {
            if ((flags & G_ASK_PASSWORD_ANONYMOUS_SUPPORTED) != 0) {
                g_api.g_mount_operation_set_anonymous(op, 0);
            }
            if ((flags & G_ASK_PASSWORD_NEED_USERNAME) != 0) {
                g_api.g_mount_operation_set_username(op, user);
            }
            if ((flags & G_ASK_PASSWORD_NEED_DOMAIN) != 0) {
                g_api.g_mount_operation_set_domain(op, domain);
            }
            if ((flags & G_ASK_PASSWORD_NEED_PASSWORD) != 0) {
                g_api.g_mount_operation_set_password(op, pass);
            }
            if ((flags & G_ASK_PASSWORD_SAVING_SUPPORTED) != 0) {
                int clamped = (save == G_PASSWORD_SAVE_PERMANENTLY) ? G_PASSWORD_SAVE_PERMANENTLY
                            : (save == G_PASSWORD_SAVE_FOR_SESSION) ? G_PASSWORD_SAVE_FOR_SESSION
                            : G_PASSWORD_SAVE_NEVER;
                g_api.g_mount_operation_set_password_save(op, clamped);
            }
        }
        explicit_bzero(pass, sizeof(pass));
        explicit_bzero(user, sizeof(user));
        explicit_bzero(domain, sizeof(domain));
        g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_HANDLED);
        return 0;
    }

    if (prompt == GIO_ST_ASK_QUESTION) {
        int picked = s->reply_choice;
        int valid = (picked >= 0 && picked < s->choice_count);
        s->pending_prompt = 0;
        s->reply_ready = 0;
        s->net_ticks = 0;
        if (s->state == GIO_ST_ASK_QUESTION) {
            s->state = GIO_ST_RUNNING;
            pthread_cond_broadcast(&s->cond);
        }
        void *op = s->op;
        pthread_mutex_unlock(&s->mu);

        if (valid) {
            g_api.g_mount_operation_set_choice(op, picked);
            g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_HANDLED);
        } else {
            g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
        }
        return 0;
    }

    pthread_mutex_unlock(&s->mu);
    return 0;
}

// Schedules `on_deliver_reply` on the session's GMainContext without holding `s->mu` across GLib calls.
static void gio_schedule_reply(GioSession *s) {
    void *ctx = NULL;
    pthread_mutex_lock(&s->mu);
    if (s->loop_active && s->ctx && !s->reply_scheduled) {
        s->reply_scheduled = 1;
        s->refcount++;
        ctx = g_api.g_main_context_ref(s->ctx);
    }
    pthread_mutex_unlock(&s->mu);
    if (!ctx) return;

    void *src = g_api.g_idle_source_new();
    g_api.g_source_set_callback(src, on_deliver_reply, s, on_source_unref);
    g_api.g_source_attach(src, ctx);
    g_api.g_source_unref(src);
    g_api.g_main_context_unref(ctx);
}

static void on_ask_password(void *op, const char *message, const char *default_user,
                            const char *default_domain, uint32_t flags, void *user_data) {
    // Stop GMountOperation's default RUN_LAST handler, which would otherwise queue an idle
    // G_MOUNT_OPERATION_UNHANDLED reply on the global default context and retain `op`.
    g_api.g_signal_stop_emission_by_name(op, "ask-password");
    GioSession *s = (GioSession *)user_data;
    pthread_mutex_lock(&s->mu);
    if (s->cancelled || s->aborted || s->pending_prompt != 0
        || s->prompt_rounds >= GIO_MAX_PROMPTS
        || (flags & G_ASK_PASSWORD_TCRYPT) != 0) {
        pthread_mutex_unlock(&s->mu);
        g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
        return;
    }
    s->prompt_rounds++;
    s->prompt_flags = flags;
    copy_cstr(s->message, sizeof(s->message), message);
    copy_cstr(s->default_user, sizeof(s->default_user), default_user);
    copy_cstr(s->default_domain, sizeof(s->default_domain), default_domain);
    s->choice_count = 0;
    s->reply_ready = 0;
    s->reply_abort = 0;
    s->reply_anonymous = 0;
    s->reply_save = G_PASSWORD_SAVE_NEVER;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    s->pending_prompt = GIO_ST_ASK_PASSWORD;
    s->state = GIO_ST_ASK_PASSWORD;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    // Return immediately so the GMainLoop stays live for `aborted` and completion callbacks.
}

static void on_ask_question(void *op, const char *message, const char *const *choices, void *user_data) {
    // Stop GMountOperation's default RUN_LAST handler before returning asynchronously.
    g_api.g_signal_stop_emission_by_name(op, "ask-question");
    GioSession *s = (GioSession *)user_data;
    pthread_mutex_lock(&s->mu);
    if (s->cancelled || s->aborted || s->pending_prompt != 0
        || s->prompt_rounds >= GIO_MAX_PROMPTS
        || !choices || !choices[0]) {
        pthread_mutex_unlock(&s->mu);
        g_api.g_mount_operation_reply(op, G_MOUNT_OPERATION_ABORTED);
        return;
    }
    s->prompt_rounds++;
    s->prompt_flags = 0;
    copy_cstr(s->message, sizeof(s->message), message);
    s->choice_count = 0;
    while (s->choice_count < GIO_MAX_CHOICES && choices[s->choice_count] != NULL) {
        copy_cstr(s->choices[s->choice_count], sizeof(s->choices[0]), choices[s->choice_count]);
        s->choice_count++;
    }
    s->reply_ready = 0;
    s->reply_abort = 0;
    s->reply_choice = -1;
    s->pending_prompt = GIO_ST_ASK_QUESTION;
    s->state = GIO_ST_ASK_QUESTION;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    // Return immediately so the GMainLoop stays live for `aborted` and completion callbacks.
}

static void on_aborted(void *op, void *user_data) {
    (void)op;
    GioSession *s = (GioSession *)user_data;
    pthread_mutex_lock(&s->mu);
    s->aborted = 1;
    s->pending_prompt = 0;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    if (s->state == GIO_ST_ASK_PASSWORD || s->state == GIO_ST_ASK_QUESTION) {
        s->state = GIO_ST_RUNNING;
    }
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
}

static void on_mount_done(void *source, void *res, void *user_data) {
    GioSession *s = (GioSession *)user_data;
    GError *err = NULL;
    gboolean ok = g_api.g_file_mount_enclosing_volume_finish(source, res, &err);
    GQuark io_q = g_api.g_io_error_quark();

    int code = GIO_RES_FAILED;
    char lpath[GIO_MAX_PATH];
    char emsg[GIO_MAX_MSG];
    lpath[0] = '\0';
    emsg[0] = '\0';

    int already = (!ok && err && err->domain == io_q && err->code == G_IO_ERROR_ALREADY_MOUNTED);
    if (ok || already) {
        char *p = g_api.g_file_get_path(source);
        if (!p || p[0] != '/') {
            if (p) g_api.g_free(p);
            p = NULL;
            void *fresh = g_api.g_file_new_for_uri(s->uri);
            if (fresh) {
                p = g_api.g_file_get_path(fresh);
                g_api.g_object_unref(fresh);
            }
        }
        if (p && p[0] == '/') {
            // A remembered path may name an earlier mount (another user, say). It is left empty then,
            // and the caller asks a fresh process.
            if (gio_share_live(p)) copy_cstr(lpath, sizeof(lpath), p);
            code = already ? GIO_RES_ALREADY : GIO_RES_OK;
        } else {
            code = GIO_RES_NO_FUSE;
        }
        if (p) g_api.g_free(p);
    } else {
        pthread_mutex_lock(&s->mu);
        int was_timed_out = s->timed_out;
        int was_cancelled = s->cancelled;
        pthread_mutex_unlock(&s->mu);

        if (was_timed_out) {
            code = GIO_RES_TIMED_OUT;
        } else if (was_cancelled) {
            code = GIO_RES_CANCELLED;
        } else if (err) {
            copy_cstr(emsg, sizeof(emsg), err->message);
            if (err->domain == io_q) {
                switch (err->code) {
                    case G_IO_ERROR_CANCELLED:
                    case G_IO_ERROR_FAILED_HANDLED:
                        code = GIO_RES_CANCELLED;
                        break;
                    case G_IO_ERROR_NOT_SUPPORTED:
                        code = GIO_RES_UNSUPPORTED;
                        break;
                    case G_IO_ERROR_PERMISSION_DENIED:
                        code = GIO_RES_AUTH_REQUIRED;
                        break;
                    case G_IO_ERROR_TIMED_OUT:
                        code = GIO_RES_TIMED_OUT;
                        break;
                    case G_IO_ERROR_NOT_FOUND:
                    case G_IO_ERROR_HOST_NOT_FOUND:
                    case G_IO_ERROR_HOST_UNREACHABLE:
                    case G_IO_ERROR_NETWORK_UNREACHABLE:
                    case G_IO_ERROR_CONNECTION_REFUSED:
                        code = GIO_RES_UNREACHABLE;
                        break;
                    default:
                        code = GIO_RES_FAILED;
                        break;
                }
            }
        }
    }
    if (err) g_api.g_error_free(err);

    pthread_mutex_lock(&s->mu);
    s->pending_prompt = 0;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    copy_cstr(s->local_path, sizeof(s->local_path), lpath);
    copy_cstr(s->error_msg, sizeof(s->error_msg), emsg);
    s->result_code = code;
    s->state = GIO_ST_DONE;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);

    g_api.g_main_loop_quit(s->loop);
}

static void gio_mark_thread_exited(GioSession *s) {
    pthread_mutex_lock(&s->mu);
    s->thread_exited = 1;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    gio_session_unref(s);
}

static void *gio_thread_main(void *arg) {
    GioSession *s = (GioSession *)arg;
    pthread_mutex_lock(&s->mu);
    int early_cancel = s->cancelled;
    pthread_mutex_unlock(&s->mu);
    if (early_cancel) {
        pthread_mutex_lock(&s->mu);
        s->result_code = GIO_RES_CANCELLED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mu);
        gio_mark_thread_exited(s);
        return NULL;
    }

    void *ctx = g_api.g_main_context_new();
    g_api.g_main_context_push_thread_default(ctx);

    void *file = g_api.g_file_new_for_uri(s->uri);
    if (!file) {
        pthread_mutex_lock(&s->mu);
        s->result_code = GIO_RES_FAILED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mu);
        g_api.g_main_context_pop_thread_default(ctx);
        g_api.g_main_context_unref(ctx);
        gio_mark_thread_exited(s);
        return NULL;
    }

    // Fast path: if the location is already mounted and has a GVfs FUSE path, finish immediately.
    char *existing = g_api.g_file_get_path(file);
    if (existing && existing[0] == '/' && gio_share_live(existing)) {
        pthread_mutex_lock(&s->mu);
        copy_cstr(s->local_path, sizeof(s->local_path), existing);
        s->result_code = GIO_RES_ALREADY;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mu);
        g_api.g_free(existing);
        g_api.g_object_unref(file);
        g_api.g_main_context_pop_thread_default(ctx);
        g_api.g_main_context_unref(ctx);
        gio_mark_thread_exited(s);
        return NULL;
    }
    if (existing) g_api.g_free(existing);

    void *op = g_api.g_mount_operation_new();
    g_api.g_signal_connect_data(op, "ask-password", (GCallback)on_ask_password, s, NULL, 0);
    g_api.g_signal_connect_data(op, "ask-question", (GCallback)on_ask_question, s, NULL, 0);
    g_api.g_signal_connect_data(op, "aborted", (GCallback)on_aborted, s, NULL, 0);

    s->loop = g_api.g_main_loop_new(ctx, 0);
    void *timer = g_api.g_timeout_source_new(1000);
    g_api.g_source_set_callback(timer, on_net_tick, s, NULL);
    g_api.g_source_attach(timer, ctx);

    pthread_mutex_lock(&s->mu);
    s->ctx = ctx;
    s->op = op;
    s->loop_active = 1;
    pthread_mutex_unlock(&s->mu);

    g_api.g_file_mount_enclosing_volume(file, 0, op, s->cancellable, on_mount_done, s);
    g_api.g_main_loop_run(s->loop);

    pthread_mutex_lock(&s->mu);
    s->loop_active = 0;
    s->pending_prompt = 0;
    s->op = NULL;
    s->ctx = NULL;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    pthread_mutex_unlock(&s->mu);

    g_api.g_source_destroy(timer);
    g_api.g_source_unref(timer);
    g_api.g_main_loop_unref(s->loop);
    s->loop = NULL;
    g_api.g_mount_operation_set_password(op, NULL);
    g_api.g_object_unref(op);
    g_api.g_object_unref(file);
    g_api.g_main_context_pop_thread_default(ctx);
    g_api.g_main_context_unref(ctx);

    pthread_mutex_lock(&s->mu);
    if (s->state != GIO_ST_DONE) {
        s->result_code = s->cancelled ? GIO_RES_CANCELLED : GIO_RES_FAILED;
        s->state = GIO_ST_DONE;
    }
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    gio_mark_thread_exited(s);
    return NULL;
}

static void *gio_stall_thread_main(void *arg) {
    GioSession *s = (GioSession *)arg;
    uint32_t ms = s->stall_ms;
    int mode = s->stall_post_done;
    if (mode >= 1) {
        // Publish DONE before stalling during cleanup to exercise post-completion bounded close.
        pthread_mutex_lock(&s->mu);
        s->result_code = GIO_RES_CANCELLED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mu);
    }
    if (mode == 2) {
        // Simulate a thread-local destructor stalling after `thread_exited` is published.
        gio_mark_thread_exited(s);
    }
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
    if (mode == 0) {
        pthread_mutex_lock(&s->mu);
        s->result_code = GIO_RES_CANCELLED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
        pthread_mutex_unlock(&s->mu);
    }
    if (mode != 2) {
        gio_mark_thread_exited(s);
    }
    return NULL;
}

static GioSession *gio_session_alloc(void) {
    GioSession *s = (GioSession *)calloc(1, sizeof(GioSession));
    if (!s) return NULL;
    s->refcount = 2;
    s->state = GIO_ST_RUNNING;
    s->result_code = GIO_RES_FAILED;

    if (pthread_mutex_init(&s->mu, NULL) != 0) {
        free(s);
        return NULL;
    }
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (pthread_cond_init(&s->cond, &attr) != 0) {
        pthread_condattr_destroy(&attr);
        pthread_mutex_destroy(&s->mu);
        free(s);
        return NULL;
    }
    pthread_condattr_destroy(&attr);
    return s;
}

int32_t blood_gio_available(void) {
    pthread_once(&g_init_once, gio_load_once);
    return g_api_ready;
}

// Let GVfs resolve its own FUSE path, including the mounted user's session and port.
// Never turn an ordinary path into a new connection.
uint64_t blood_gio_smb_open(const char *path) {
    if (!blood_gio_available()) return 0;
    void *file = g_api.g_file_new_for_path(path);
    if (!file) return 0;
    void *it = NULL;
    if (g_api.g_file_has_uri_scheme(file, "smb")) {
        const int nofollow = 1; // G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS
        it = g_api.g_file_enumerate_children(file,
            "standard::name,standard::type,standard::size,time::modified,access::can-execute",
            nofollow, NULL, NULL);
    }
    g_api.g_object_unref(file);
    return (uintptr_t)it;
}

typedef struct {
    uint64_t size, modified;
    int32_t type, known, executable;
} SmbEntry;

// Positive name length, zero at EOF, negative to discard the entire enumeration.
int32_t blood_gio_smb_next(uint64_t handle, char *name, size_t cap, SmbEntry *out) {
    GError *err = NULL;
    void *info = g_api.g_file_enumerator_next_file((void *)(uintptr_t)handle, NULL, &err);
    if (err) {
        g_api.g_error_free(err);
        return -1;
    }
    if (!info) return 0;
    const char *leaf = g_api.g_file_info_get_name(info);
    size_t n = leaf ? strlen(leaf) : 0;
    if (!n || n > cap || strchr(leaf, '/') || !strcmp(leaf, ".") || !strcmp(leaf, "..")) {
        g_api.g_object_unref(info);
        return -1;
    }
    memcpy(name, leaf, n);
    *out = (SmbEntry){ .type = g_api.g_file_info_get_file_type(info) };
    if (g_api.g_file_info_has_attribute(info, "time::modified") &&
        g_api.g_file_info_has_attribute(info, "standard::size")) {
        out->known = 1;
        out->size = g_api.g_file_info_get_attribute_uint64(info, "standard::size");
        out->modified = g_api.g_file_info_get_attribute_uint64(info, "time::modified");
        // gvfsd-fuse grants owner execute permission unless explicitly denied.
        out->executable = !g_api.g_file_info_has_attribute(info, "access::can-execute") ||
                          g_api.g_file_info_get_attribute_boolean(info, "access::can-execute");
    }
    g_api.g_object_unref(info);
    return (int32_t)n;
}

void blood_gio_smb_close(uint64_t handle) {
    g_api.g_object_unref((void *)(uintptr_t)handle);
}

uint64_t blood_gio_start(const uint8_t *uri, size_t uri_len) {
    pthread_once(&g_init_once, gio_load_once);
    if (!g_api_ready || !uri || uri_len == 0 || uri_len > GIO_MAX_URI) return 0;
    for (size_t i = 0; i < uri_len; i++) {
        if (uri[i] == 0) return 0;
    }

    GioSession *s = gio_session_alloc();
    if (!s) return 0;
    memcpy(s->uri, uri, uri_len);
    s->uri[uri_len] = '\0';

    s->cancellable = g_api.g_cancellable_new();
    if (!s->cancellable) {
        s->refcount = 1;
        gio_session_unref(s);
        return 0;
    }

    if (pthread_create(&s->thread, NULL, gio_thread_main, s) != 0) {
        s->refcount = 1;
        gio_session_unref(s);
        return 0;
    }
    return (uint64_t)(uintptr_t)s;
}

// Test helper: spawns a session thread that ignores cancellation for `sleep_ms`
// (`mode`: 0 = pre-DONE stall, 1 = post-DONE cleanup stall, 2 = post-thread_exited TLS stall)
// to exercise `blood_gio_close`'s strictly bounded join and detach path.
uint64_t blood_gio_test_stall(uint32_t sleep_ms, int32_t mode) {
    if (sleep_ms == 0 || sleep_ms > 5000 || mode < 0 || mode > 2) return 0;
    GioSession *s = gio_session_alloc();
    if (!s) return 0;
    s->stall_ms = sleep_ms;
    s->stall_post_done = mode;
    if (pthread_create(&s->thread, NULL, gio_stall_thread_main, s) != 0) {
        s->refcount = 1;
        gio_session_unref(s);
        return 0;
    }
    return (uint64_t)(uintptr_t)s;
}

static gboolean test_fire_prompt(void *user_data) {
    GioSession *s = (GioSession *)user_data;
    if (s->test_prompt_mode == 0) {
        g_api.g_signal_emit_by_name(s->op, "ask-password", "Password required", "ana", "",
                                    (uint32_t)G_ASK_PASSWORD_NEED_PASSWORD);
    } else {
        const char *choices[] = { "Log In Anyway", "No", "Cancel Login", NULL };
        g_api.g_signal_emit_by_name(s->op, "ask-question", "Verify host key", choices);
    }
    // Drain the global default context to prove the default RUN_LAST handler did not queue
    // a spurious G_MOUNT_OPERATION_UNHANDLED reply.
    while (g_api.g_main_context_iteration(NULL, 0)) {}
    return 0;
}

static gboolean test_fire_abort(void *user_data) {
    GioSession *s = (GioSession *)user_data;
    while (g_api.g_main_context_iteration(NULL, 0)) {}
    void *op = NULL;
    pthread_mutex_lock(&s->mu);
    if (!s->loop_active || !s->op || s->state == GIO_ST_DONE) {
        pthread_mutex_unlock(&s->mu);
        return 0;
    }
    op = s->op;
    pthread_mutex_unlock(&s->mu);

    g_api.g_signal_emit_by_name(op, "aborted");
    while (g_api.g_main_context_iteration(NULL, 0)) {}

    pthread_mutex_lock(&s->mu);
    if (s->state != GIO_ST_DONE) {
        s->result_code = (s->test_reply_count == 0) ? GIO_RES_UNREACHABLE : GIO_RES_UNSUPPORTED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
    }
    pthread_mutex_unlock(&s->mu);
    g_api.g_main_loop_quit(s->loop);
    return 0;
}

static gboolean test_fire_safety_timeout(void *user_data) {
    GioSession *s = (GioSession *)user_data;
    pthread_mutex_lock(&s->mu);
    if (s->state != GIO_ST_DONE) {
        s->result_code = GIO_RES_TIMED_OUT;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
    }
    pthread_mutex_unlock(&s->mu);
    g_api.g_main_loop_quit(s->loop);
    return 0;
}

static void on_test_op_reply(void *op, int result, void *user_data) {
    GioSession *s = (GioSession *)user_data;
    int got_choice = g_api.g_mount_operation_get_choice(op);
    pthread_mutex_lock(&s->mu);
    s->test_reply_count++;
    s->pending_prompt = 0;
    int count = s->test_reply_count;
    int want_choice = s->test_expected_choice;
    int mode = s->test_prompt_mode;
    if (mode == 1) {
        if (count == 1 && result == G_MOUNT_OPERATION_HANDLED && got_choice == want_choice) {
            s->result_code = GIO_RES_AUTH_REQUIRED;
        } else {
            s->result_code = GIO_RES_UNSUPPORTED;
        }
    } else {
        s->result_code = (result == G_MOUNT_OPERATION_ABORTED && count == 1) ? GIO_RES_CANCELLED : GIO_RES_UNSUPPORTED;
    }
    s->state = GIO_ST_DONE;
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    g_api.g_main_loop_quit(s->loop);
}

static void *gio_test_prompt_thread_main(void *arg) {
    GioSession *s = (GioSession *)arg;
    void *ctx = g_api.g_main_context_new();
    g_api.g_main_context_push_thread_default(ctx);

    void *op = g_api.g_mount_operation_new();
    g_api.g_signal_connect_data(op, "ask-password", (GCallback)on_ask_password, s, NULL, 0);
    g_api.g_signal_connect_data(op, "ask-question", (GCallback)on_ask_question, s, NULL, 0);
    g_api.g_signal_connect_data(op, "aborted", (GCallback)on_aborted, s, NULL, 0);
    g_api.g_signal_connect_data(op, "reply", (GCallback)on_test_op_reply, s, NULL, 0);

    s->loop = g_api.g_main_loop_new(ctx, 0);
    pthread_mutex_lock(&s->mu);
    s->ctx = ctx;
    s->op = op;
    s->loop_active = 1;
    pthread_mutex_unlock(&s->mu);

    void *idle = g_api.g_idle_source_new();
    g_api.g_source_set_callback(idle, test_fire_prompt, s, NULL);
    g_api.g_source_attach(idle, ctx);
    g_api.g_source_unref(idle);

    void *safety_timer = g_api.g_timeout_source_new(s->stall_ms);
    g_api.g_source_set_callback(safety_timer, test_fire_safety_timeout, s, NULL);
    g_api.g_source_attach(safety_timer, ctx);

    g_api.g_main_loop_run(s->loop);

    pthread_mutex_lock(&s->mu);
    s->loop_active = 0;
    s->pending_prompt = 0;
    s->op = NULL;
    s->ctx = NULL;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    if (s->state != GIO_ST_DONE) {
        s->result_code = s->cancelled ? GIO_RES_CANCELLED : GIO_RES_FAILED;
        s->state = GIO_ST_DONE;
        pthread_cond_broadcast(&s->cond);
    }
    pthread_mutex_unlock(&s->mu);

    g_api.g_source_destroy(safety_timer);
    g_api.g_source_unref(safety_timer);
    g_api.g_main_loop_unref(s->loop);
    s->loop = NULL;
    g_api.g_mount_operation_set_password(op, NULL);
    g_api.g_object_unref(op);
    g_api.g_main_context_pop_thread_default(ctx);
    g_api.g_main_context_unref(ctx);
    gio_mark_thread_exited(s);
    return NULL;
}

// Test helper: runs a real GMainContext/GMountOperation signal emission loop
// (`mode`: 0 = password prompt aborted via `blood_gio_test_trigger_abort` without UI input;
// 1 = 3-choice question prompt asserting exactly one reply matching `expected_choice`).
uint64_t blood_gio_test_prompt(int32_t mode, int32_t expected_choice, uint32_t safety_ms) {
    pthread_once(&g_init_once, gio_load_once);
    if (!g_api_ready || (mode != 0 && mode != 1) || safety_ms == 0 || safety_ms > 5000) return 0;
    GioSession *s = gio_session_alloc();
    if (!s) return 0;
    s->test_prompt_mode = mode;
    s->test_expected_choice = expected_choice;
    s->stall_ms = safety_ms;
    if (pthread_create(&s->thread, NULL, gio_test_prompt_thread_main, s) != 0) {
        s->refcount = 1;
        gio_session_unref(s);
        return 0;
    }
    return (uint64_t)(uintptr_t)s;
}

// Test helper: triggers a real `aborted` signal on the test prompt session's GMainContext.
void blood_gio_test_trigger_abort(uint64_t handle) {
    if (handle == 0 || !g_api_ready) return;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    void *ctx = NULL;
    pthread_mutex_lock(&s->mu);
    if (s->loop_active && s->ctx) {
        s->refcount++;
        ctx = g_api.g_main_context_ref(s->ctx);
    }
    pthread_mutex_unlock(&s->mu);
    if (!ctx) return;

    void *src = g_api.g_idle_source_new();
    g_api.g_source_set_callback(src, test_fire_abort, s, on_source_unref);
    g_api.g_source_attach(src, ctx);
    g_api.g_source_unref(src);
    g_api.g_main_context_unref(ctx);
}

// Test helper: exposes the check that a remembered FUSE path is still mounted.
int32_t blood_gio_test_share_live(const uint8_t *path, size_t path_len) {
    char buf[GIO_MAX_PATH];
    if (!path || path_len >= sizeof(buf)) return 0;
    copy_bytes_z(buf, sizeof(buf), path, path_len);
    return gio_share_live(buf);
}

int32_t blood_gio_poll(uint64_t handle, uint32_t timeout_ms) {
    if (handle == 0) return GIO_ST_DONE;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    if (s->state == GIO_ST_RUNNING && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)timeout_ms * 1000000ULL;
        ts.tv_sec += (time_t)(ns / 1000000000ULL);
        ts.tv_nsec = (long)(ns % 1000000000ULL);
        while (s->state == GIO_ST_RUNNING) {
            int rc = pthread_cond_timedwait(&s->cond, &s->mu, &ts);
            if (rc == ETIMEDOUT) break;
        }
    }
    int st = s->state;
    pthread_mutex_unlock(&s->mu);
    return st;
}

uint32_t blood_gio_prompt_flags(uint64_t handle) {
    if (handle == 0) return 0;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    uint32_t flags = s->prompt_flags;
    pthread_mutex_unlock(&s->mu);
    return flags;
}

int32_t blood_gio_choice_count(uint64_t handle) {
    if (handle == 0) return 0;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    int32_t n = s->choice_count;
    pthread_mutex_unlock(&s->mu);
    return n;
}

int32_t blood_gio_result_code(uint64_t handle) {
    if (handle == 0) return GIO_RES_FAILED;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    int32_t code = s->result_code;
    pthread_mutex_unlock(&s->mu);
    return code;
}

uint64_t blood_gio_read_text(uint64_t handle, int32_t kind, uint8_t *out, size_t out_cap) {
    if (handle == 0 || !out || out_cap == 0) return 0;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    const char *src = NULL;
    if (kind == GIO_TXT_MESSAGE) src = s->message;
    else if (kind == GIO_TXT_DEFAULT_USER) src = s->default_user;
    else if (kind == GIO_TXT_DEFAULT_DOMAIN) src = s->default_domain;
    else if (kind == GIO_TXT_LOCAL_PATH) src = s->local_path;
    else if (kind == GIO_TXT_ERROR_MESSAGE) src = s->error_msg;
    else if (kind >= GIO_TXT_CHOICE_BASE && kind < GIO_TXT_CHOICE_BASE + s->choice_count) {
        src = s->choices[kind - GIO_TXT_CHOICE_BASE];
    }
    size_t n = 0;
    if (src) {
        size_t slen = strlen(src);
        n = slen < out_cap ? slen : out_cap;
        memcpy(out, src, n);
    }
    pthread_mutex_unlock(&s->mu);
    return (uint64_t)n;
}

void blood_gio_reply_password(uint64_t handle, const uint8_t *user, size_t user_len,
                              const uint8_t *domain, size_t domain_len,
                              const uint8_t *pass, size_t pass_len,
                              int32_t anonymous, int32_t save_mode) {
    if (handle == 0) return;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    int schedule = 0;
    pthread_mutex_lock(&s->mu);
    if (s->pending_prompt == GIO_ST_ASK_PASSWORD && s->state == GIO_ST_ASK_PASSWORD && !s->reply_ready) {
        int bad = (user_len >= sizeof(s->reply_user))
               || (domain_len >= sizeof(s->reply_domain))
               || (pass_len >= sizeof(s->reply_password))
               || has_nul(user, user_len)
               || has_nul(domain, domain_len)
               || has_nul(pass, pass_len);
        if (bad) {
            explicit_bzero(s->reply_password, sizeof(s->reply_password));
            s->reply_abort = 1;
        } else {
            copy_bytes_z(s->reply_user, sizeof(s->reply_user), user, user_len);
            copy_bytes_z(s->reply_domain, sizeof(s->reply_domain), domain, domain_len);
            copy_bytes_z(s->reply_password, sizeof(s->reply_password), pass, pass_len);
            s->reply_anonymous = anonymous ? 1 : 0;
            s->reply_save = save_mode;
            s->reply_abort = 0;
        }
        s->reply_ready = 1;
        s->state = GIO_ST_RUNNING;
        schedule = 1;
        pthread_cond_broadcast(&s->cond);
    }
    pthread_mutex_unlock(&s->mu);
    if (schedule && g_api_ready) gio_schedule_reply(s);
}

void blood_gio_reply_question(uint64_t handle, int32_t choice) {
    if (handle == 0) return;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    int schedule = 0;
    pthread_mutex_lock(&s->mu);
    if (s->pending_prompt == GIO_ST_ASK_QUESTION && s->state == GIO_ST_ASK_QUESTION && !s->reply_ready) {
        s->reply_choice = choice;
        s->reply_abort = (choice < 0 || choice >= s->choice_count) ? 1 : 0;
        s->reply_ready = 1;
        s->state = GIO_ST_RUNNING;
        schedule = 1;
        pthread_cond_broadcast(&s->cond);
    }
    pthread_mutex_unlock(&s->mu);
    if (schedule && g_api_ready) gio_schedule_reply(s);
}

void blood_gio_cancel(uint64_t handle) {
    if (handle == 0) return;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    pthread_mutex_lock(&s->mu);
    s->cancelled = 1;
    s->reply_abort = 1;
    explicit_bzero(s->reply_password, sizeof(s->reply_password));
    if (s->state == GIO_ST_ASK_PASSWORD || s->state == GIO_ST_ASK_QUESTION) {
        s->state = GIO_ST_RUNNING;
    }
    pthread_cond_broadcast(&s->cond);
    pthread_mutex_unlock(&s->mu);
    if (g_api_ready) {
        gio_schedule_reply(s);
        if (s->cancellable) g_api.g_cancellable_cancel(s->cancellable);
    }
}

static uint64_t mono_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

// Cancels and closes a session with a strictly bounded wait (`wait_ms`). Never calls unbounded
// `pthread_join`: waits for `thread_exited` within a monotonic deadline, then uses
// `pthread_tryjoin_np` / `pthread_clockjoin_np(CLOCK_MONOTONIC)` on that same deadline, detaching
// safely via refcounting if any stage (pre-DONE, post-DONE cleanup, or post-publication TLS
// teardown) exceeds `wait_ms`.
int32_t blood_gio_close(uint64_t handle, uint32_t wait_ms) {
    if (handle == 0) return 1;
    GioSession *s = (GioSession *)(uintptr_t)handle;
    blood_gio_cancel(handle);

    uint64_t deadline_ns = mono_now_ns() + (uint64_t)wait_ms * 1000000ULL;
    struct timespec ts;
    ts.tv_sec = (time_t)(deadline_ns / 1000000000ULL);
    ts.tv_nsec = (long)(deadline_ns % 1000000000ULL);

    pthread_mutex_lock(&s->mu);
    if (!s->thread_exited && wait_ms > 0) {
        while (!s->thread_exited) {
            int rc = pthread_cond_timedwait(&s->cond, &s->mu, &ts);
            if (rc == ETIMEDOUT) break;
        }
    }
    int exited = s->thread_exited;
    pthread_mutex_unlock(&s->mu);

    int joined = 0;
    if (pthread_tryjoin_np(s->thread, NULL) == 0) {
        joined = 1;
    } else if (exited && wait_ms > 0 && mono_now_ns() < deadline_ns) {
        if (pthread_clockjoin_np(s->thread, NULL, CLOCK_MONOTONIC, &ts) == 0) {
            joined = 1;
        }
    }

    if (!joined) {
        pthread_detach(s->thread);
    }
    gio_session_unref(s);
    return joined;
}
