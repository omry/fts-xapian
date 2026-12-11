/* Copyright (c) 2019 Joan Moreau <jom@grosjo.net>, see the included COPYING file */

#include "fts-xapian-plugin.h"

/* Best-effort notification only. Reclamation requires independent live-GUID,
 * process-reference and recovery checks in the background maintenance worker. */
#include "guid.h"
#include "mailbox-list.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static MODULE_CONTEXT_DEFINE_INIT(fts_xapian_delete_module,
                                  &mail_storage_module_register);
struct fts_xapian_delete_context {
    union mailbox_module_context module_ctx;
};

static void fts_xapian_record_deleted(int root, const char *guid)
{
    int queue = -1, marker = -1;
    struct stat st;
    int saved = 0;
    if (mkdirat(root, ".deleted", 0700) < 0 && errno != EEXIST) goto failed;
    queue = openat(root, ".deleted", O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (queue < 0) goto failed;
    if (fstat(queue, &st) < 0) goto failed;
    if (st.st_uid != geteuid() || (st.st_mode & 0077) != 0) {
        errno = EPERM; goto failed;
    }
    marker = openat(queue, guid, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (marker < 0) {
        if (errno == EEXIST) goto done;
        goto failed;
    }
    if (write(marker, "1\n", 2) != 2) goto failed;
    /* No fsync on the IMAP path: missed/torn tickets are covered by reconciliation. */
    goto done;
failed:
    saved = errno;
    i_warning("FTS Xapian: deletion notification unavailable (errno=%d)", saved);
done:
    if (marker >= 0) close(marker);
    if (queue >= 0) close(queue);
}

static int fts_xapian_delete_box(struct mailbox *box)
{
    struct fts_xapian_delete_context *ctx =
        MODULE_CONTEXT_REQUIRE(box, fts_xapian_delete_module);
    struct mailbox_metadata metadata;
    char guid[33];
    int root = -1;
    struct stat st;
    /* Capture identity before successful deletion makes metadata inaccessible.
     * Neither an unavailable GUID nor a notification failure may fail DELETE. */
    if (mailbox_get_metadata(box, MAILBOX_METADATA_GUID, &metadata) == 0) {
        const char *path = mailbox_list_get_root_forced(box->list,
                                                       MAILBOX_LIST_PATH_TYPE_INDEX);
        i_strocpy(guid, guid_128_to_string(metadata.guid), sizeof(guid));
        if (path != NULL) {
            path = t_strconcat(path, "/xapian-indexes", NULL);
            root = open(path, O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            if (root >= 0 && (fstat(root, &st) < 0 ||
                st.st_uid != geteuid() || (st.st_mode & 0022) != 0)) {
                close(root); root = -1;
            }
        }
    }
    int ret = ctx->module_ctx.super.delete_box(box);
    if (ret == 0 && root >= 0) fts_xapian_record_deleted(root, guid);
    if (root >= 0) close(root);
    return ret;
}

static void fts_xapian_mailbox_allocated(struct mailbox *box)
{
    struct mailbox_vfuncs *v = box->vlast;
    if (v->delete_box == NULL) return;
    struct fts_xapian_delete_context *ctx =
        p_new(box->pool, struct fts_xapian_delete_context, 1);
    ctx->module_ctx.super = *v;
    box->vlast = &ctx->module_ctx.super;
    v->delete_box = fts_xapian_delete_box;
    MODULE_CONTEXT_SET(box, fts_xapian_delete_module, ctx);
}

const char *fts_xapian_plugin_version = DOVECOT_ABI_VERSION;

struct fts_xapian_user_module fts_xapian_user_module = MODULE_CONTEXT_INIT(&mail_user_module_register);

static void fts_xapian_mail_user_deinit(struct mail_user *user)
{
#if ((DOVECOT_VERSION_MINOR > 2) || (DOVECOT_VERSION_MAJOR > 2) || (FTS_DOVECOT24 > 0))
	struct fts_xapian_user *fuser = FTS_XAPIAN_USER_CONTEXT_REQUIRE(user);
#else
	struct fts_xapian_user *fuser = FTS_XAPIAN_USER_CONTEXT(user);
#endif

#ifdef FTS_DOVECOT24
	settings_free(fuser->set);
#else
	fts_mail_user_deinit(user);
#endif
	fuser->module_ctx.super.deinit(user);
}

#ifdef FTS_DOVECOT24

int fts_xapian_mail_user_get(struct mail_user *user, struct event *event,
	struct fts_xapian_user **fuser_r, const char **error_r)
{
	struct fts_xapian_user *fuser = FTS_XAPIAN_USER_CONTEXT_REQUIRE(user);
	struct fts_xapian_settings *set;

	if (settings_get(event, &fts_xapian_setting_parser_info, 0, &set, error_r) < 0) 
	{
		return -1;
	}

	/* Reference the user even when fuser is already initialized */
	if (fts_mail_user_init(user, event, FALSE, error_r) < 0) 
	{
		settings_free(set);
		return -1;
	}
	if (fuser->set == NULL)
		fuser->set = set;
	else
		settings_free(set);

	*fuser_r = fuser;
	return 0;
}

static void fts_xapian_mail_user_created(struct mail_user *user)
{
	struct fts_xapian_user *fuser;
	struct mail_user_vfuncs *v = user->vlast;

	fuser = p_new(user->pool, struct fts_xapian_user, 1);
	fuser->module_ctx.super = *v;
	user->vlast = &fuser->module_ctx.super;
	v->deinit = fts_xapian_mail_user_deinit;
	MODULE_CONTEXT_SET(user, fts_xapian_user_module, fuser);
}

#else

static void fts_xapian_mail_user_created(struct mail_user *user)
{
	const char *error;

	struct mail_user_vfuncs *v = user->vlast;
	struct fts_xapian_user *fuser;

	fuser = p_new(user->pool, struct fts_xapian_user, 1);

	fuser->set.verbose		= 0;
	fuser->set.lowmemory	= XAPIAN_MIN_RAM;
	fuser->set.partial		= XAPIAN_DEFAULT_PARTIAL;
	fuser->set.maxthreads	= 0;

	const char * env = mail_user_plugin_getenv(user, XAPIAN_LABEL);
	if (env == NULL)
	{
		i_warning("FTS Xapian: missing configuration - Using default values");
	}
	else
	{
		long len;
		const char *const *tmp;

		for (tmp = t_strsplit_spaces(env, " "); *tmp != NULL; tmp++)
		{
			if (strncmp(*tmp, "partial=",8)==0)
			{
				len=atol(*tmp + 8);
				if(len<3)
				{
					i_error("FTS Xapian: 'partial' parameter is incorrect (%ld). Try 'partial=%ld'",len,XAPIAN_DEFAULT_PARTIAL);
					len=XAPIAN_DEFAULT_PARTIAL;
				}
				fuser->set.partial = len;
			}
			else if (strncmp(*tmp,"verbose=",8)==0)
			{
				len=atol(*tmp + 8);
				if(len>0) { fuser->set.verbose = len; }
			}
			else if (strncmp(*tmp,"lowmemory=",10)==0)
			{
				len=atol(*tmp + 10);
				if(len>0) { fuser->set.lowmemory = len; }
			}
			else if (strncmp(*tmp,"maxthreads=",11)==0)
			{
				len=atol(*tmp + 11);
				if(len>0) { fuser->set.maxthreads = len; }
			}
			else if (strncmp(*tmp,"attachments=",12)==0)
			{
				// Legacy
			}
			else if (strncmp(*tmp,"full=",5)==0)
			{
				// Legacy
			}
			else if (strncmp(*tmp,"detach=",7)==0)
			{
				// Legacy
			}
			else
			{
				i_error("FTS Xapian: Invalid setting: %s", *tmp);
			}
		}
	}

#ifdef FTS_MAIL_USER_INIT_THREE_ARGS
	if (fts_mail_user_init(user, FALSE, &error) < 0) 
#else
	if (fts_mail_user_init(user, &error) < 0)
#endif

	{
		if ( fuser->set.verbose > 0 ) i_warning("FTS Xapian: %s", error);
	}

	fuser->module_ctx.super = *v;
	user->vlast = &fuser->module_ctx.super;
	v->deinit = fts_xapian_mail_user_deinit;

	MODULE_CONTEXT_SET(user, fts_xapian_user_module, fuser);
}
#endif

static struct mail_storage_hooks fts_xapian_mail_storage_hooks = 
{
	.mail_user_created = fts_xapian_mail_user_created,
	.mailbox_allocated = fts_xapian_mailbox_allocated
};

void fts_xapian_plugin_init(struct module *module ATTR_UNUSED)
{
	fts_backend_register(&fts_backend_xapian);
	mail_storage_hooks_add(module, &fts_xapian_mail_storage_hooks);
}

void fts_xapian_plugin_deinit(void)
{
	fts_backend_unregister(fts_backend_xapian.name);
	mail_storage_hooks_remove(&fts_xapian_mail_storage_hooks);
}

const char *fts_xapian_plugin_dependencies[] = { "fts", NULL };
