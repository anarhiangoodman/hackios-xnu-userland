/*
 * PosterBoard's data store, observed from inside: on this boot
 * -[PBFPosterExtensionDataStore initWithURL:...error:] returns nil, and the only line that reaches
 * the console is the caller's "Data store could not be created for an unknown reason", because the
 * init's own messages are below the level this image prints. Loaded into PosterBoard through
 * inject.conf (the same library as SpringBoard's adaptations, its own constructor), this prints:
 *
 *   pb26 error N: DOMAIN CODE DESCRIPTION, made at IMAGE+OFFSET ...  for every NSError PosterBoard
 *       creates through -initWithDomain:code:userInfo:, the first ERROR_LINES of them, with the
 *       frames above Foundation as image name and offset (the offset is the one in the shared cache
 *       image, comparable with tools/dsc/dsc.py addresses minus the image's base);
 *   pb26 data store init URL -> RESULT, error E  around the init itself;
 *   pb26 STEP -> RESULT, error E  for each step the init can fail on without an error of its own
 *       (the migrator's four checks and the SQLite database), whose messages are signposts;
 *   pb26 migrate URL from F to T -> RESULT, error E  around the class method the migrator's
 *       migrateDataStoreToCurrentVersion: calls, whose error that caller drops, and
 *   pb26 newest valid version -> V  for the version it migrates from (NSNotFound when no version
 *       between the minimum and the current one passes the viability check).
 *
 * Only errors with a PosterBoard frame among their callers are printed: the rest are UIKit's and
 * Foundation's own and used to take the whole budget.
 *
 * One change, not a probe: a data store version is valid only when each of its directories and
 * files carries the resource values PFPosterPathURLResourceValues() (PosterFoundation) names
 * (_PBFDetermineDataStoreViabilityForVersionWithinBaseURL, through the NSURL category method
 * -pbf_URLIsReachableAndConformToResourceValues:error:), and one of them is the file protection
 * class. The RAM disk volume has no data protection, so that key cannot read back as asked, no
 * version is ever valid and the migration from 59 to 61 fails on every one of PosterBoard's
 * attempts (render13: 1151). The category methods that compare and set resource values get the
 * dictionary without NSURLFileProtectionKey here; the first calls of each print the URL, the
 * values asked for and the answer:
 *
 *   pb26 METHOD URL asked {VALUES} -> RESULT
 */
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <xpc/xpc.h>

extern CFTypeRef SecTaskCopyValueForEntitlement(void *task, CFStringRef entitlement, CFErrorRef *error);
extern xpc_object_t xpc_copy_entitlement_for_token(const char *name, const audit_token_t *token);
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <notify.h>
#include <dispatch/dispatch.h>

enum { ERROR_LINES = 300, FRAMES = 8 };

static unsigned errors;
static id (*error_init)(id, SEL, id, long, id);
static id (*store_init)(id, SEL, id, id, id, id, BOOL, id, id *);
static BOOL (*up_to_date)(id, SEL);
static long (*migrate)(id, SEL, id *);
static BOOL (*bundle_migration)(id, SEL, id *), (*validate)(id, SEL, id *);
static id (*database_init)(id, SEL, id, unsigned long, id *);
static BOOL (*necessary_migrations)(id, SEL, id, BOOL, id *);
static BOOL (*migrate_between)(id, SEL, id, unsigned long, unsigned long, BOOL, id *);
static unsigned long (*newest_valid)(id, SEL);

static const char *
text_of(id object)
{
    if (!object) return "nil";
    id described = ((id (*)(id, SEL))objc_msgSend)(object, sel_registerName("description"));
    const char *utf8 = described ? ((const char *(*)(id, SEL))objc_msgSend)(described,
        sel_registerName("UTF8String")) : NULL;
    return utf8 ? utf8 : "?";
}

/* The callers as "image+offset", skipping this file and Foundation's NSError constructors. */
static void
callers(char *out, size_t size)
{
    void *frames[FRAMES + 4];
    int n = backtrace(frames, FRAMES + 4);
    size_t used = 0;
    out[0] = '\0';
    for (int i = 2; i < n && used + 1 < size; i++) {
        Dl_info info;
        if (!dladdr(frames[i], &info) || !info.dli_fname) continue;
        const char *name = strrchr(info.dli_fname, '/');
        name = name ? name + 1 : info.dli_fname;
        used += (size_t)snprintf(out + used, size - used, " %s+%#lx", name,
            (unsigned long)((char *)frames[i] - (char *)info.dli_fbase));
    }
}

static id
logged_error_init(id self, SEL cmd, id domain, long code, id info)
{
    id made = error_init(self, cmd, domain, code, info);
    if (errors < ERROR_LINES) {
        char where[512];
        callers(where, sizeof(where));
        if (strstr(where, "Poster")) {
            fprintf(stderr, "pb26 error %u: %s %ld %.400s, made at%s\n", errors, text_of(domain), code,
                text_of(info), where);
            errors++;
        }
    }
    return made;
}

static id
logged_store_init(id self, SEL cmd, id url, id assertions, id extensions, id observer, BOOL migrated,
    id monitor, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    fprintf(stderr, "pb26 data store init %s, extension provider %s, migrated %d\n", text_of(url),
        extensions ? class_getName(object_getClass(extensions)) : "nil", migrated);
    id made = store_init(self, cmd, url, assertions, extensions, observer, migrated, monitor, out);
    fprintf(stderr, "pb26 data store init -> %p, error %.400s\n", (void *)made, text_of(*out));
    return made;
}

static BOOL
logged_up_to_date(id self, SEL cmd)
{
    BOOL answer = up_to_date(self, cmd);
    fprintf(stderr, "pb26 isDataStoreUpToDateForCurrentVersion -> %d\n", answer);
    return answer;
}

static long
logged_migrate(id self, SEL cmd, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    long result = migrate(self, cmd, out);
    fprintf(stderr, "pb26 migrateDataStoreToCurrentVersion -> %ld, error %.400s\n", result, text_of(*out));
    return result;
}

static BOOL
logged_bundle_migration(id self, SEL cmd, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    BOOL ok = bundle_migration(self, cmd, out);
    fprintf(stderr, "pb26 performPosterBundleIdentifierMigrationIfNeeded -> %d, error %.400s\n", ok,
        text_of(*out));
    return ok;
}

static BOOL
logged_validate(id self, SEL cmd, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    BOOL ok = validate(self, cmd, out);
    fprintf(stderr, "pb26 validateDataStoreIntegrity -> %d, error %.400s\n", ok, text_of(*out));
    return ok;
}

static id
logged_database_init(id self, SEL cmd, id url, unsigned long options, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    id made = database_init(self, cmd, url, options, out);
    fprintf(stderr, "pb26 database %s options %#lx -> %p, error %.400s\n", text_of(url), options,
        (void *)made, text_of(*out));
    return made;
}

static BOOL
logged_necessary_migrations(id self, SEL cmd, id url, BOOL force, id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    BOOL ok = necessary_migrations(self, cmd, url, force, out);
    fprintf(stderr, "pb26 performNecessaryMigrations %s force %d -> %d, error %.400s\n", text_of(url),
        force, ok, text_of(*out));
    return ok;
}

enum { RESOURCE_LINES = 8 };

static BOOL (*reachable_conform)(id, SEL, id, id *), (*conforms)(id, SEL, id, id *);
static BOOL (*update_values)(id, SEL, id, id *), (*recursive_update)(id, SEL, id, id *);

static BOOL
resource_call(BOOL (*original)(id, SEL, id, id *), unsigned *calls, id self, SEL cmd, id values, id *error)
{
    BOOL ok = original(self, cmd, values, error);
    if ((*calls)++ < RESOURCE_LINES)
        fprintf(stderr, "pb26 %s %s asked %.300s -> %d\n", sel_getName(cmd), text_of(self), text_of(values), ok);
    return ok;
}

static BOOL
logged_reachable_conform(id self, SEL cmd, id values, id *error)
{
    static unsigned calls;
    return resource_call(reachable_conform, &calls, self, cmd, values, error);
}

static BOOL
logged_conforms(id self, SEL cmd, id values, id *error)
{
    static unsigned calls;
    return resource_call(conforms, &calls, self, cmd, values, error);
}

static BOOL
logged_update_values(id self, SEL cmd, id values, id *error)
{
    static unsigned calls;
    return resource_call(update_values, &calls, self, cmd, values, error);
}

static BOOL
logged_recursive_update(id self, SEL cmd, id values, id *error)
{
    static unsigned calls;
    return resource_call(recursive_update, &calls, self, cmd, values, error);
}

static BOOL
logged_migrate_between(id self, SEL cmd, id url, unsigned long from, unsigned long to, BOOL cleanup,
    id *error)
{
    id local = nil;
    id *out = error ? error : &local;
    BOOL ok = migrate_between(self, cmd, url, from, to, cleanup, out);
    fprintf(stderr, "pb26 migrate %s from %lu to %lu -> %d, error %.400s\n", text_of(url), from, to, ok,
        text_of(*out));
    return ok;
}

static unsigned long
logged_newest_valid(id self, SEL cmd)
{
    unsigned long version = newest_valid(self, cmd);
    fprintf(stderr, "pb26 newest valid version -> %lu\n", version);
    return version;
}

static void
replace_in(BOOL class_method, const char *class_name, const char *selector, IMP with, void *original)
{
    Class cls = objc_getClass(class_name);
    SEL sel = sel_registerName(selector);
    Method m = !cls ? NULL : class_method ? class_getClassMethod(cls, sel) : class_getInstanceMethod(cls, sel);
    if (!m) {
        fprintf(stderr, "pb26: no %c[%s %s] to watch\n", class_method ? '+' : '-', class_name, selector);
        return;
    }
    *(IMP *)original = method_setImplementation(m, with);
}

static void
replace(const char *class_name, const char *selector, IMP with, void *original)
{
    replace_in(NO, class_name, selector, with, original);
}

/* Reference: hchyhchyxh/hakios-arm64e-xuanwu at 45fec237, inject26.c:
 * a fresh Data store can precede ExtensionKit registration. Retry the native
 * provider/update path, without raw ivar offsets or synthetic configurations.
 * Explicit boot argument only; bounded, and never overwrite an existing poster.
 */
extern int sb26_boot_arg_present(const char *wanted);
static BOOL pb26_responds(id object, const char *name)
{
    return object && ((BOOL (*)(id, SEL, SEL))objc_msgSend)(object,
        sel_registerName("respondsToSelector:"), sel_registerName(name));
}
/* Use the same native descriptor and paired wallpaper creation path as the
 * gallery, after the lock-screen coordinator can answer a valid empty list. */
static void pb26_seed_empty_lock_role(id store)
{
    const char *list = "posterConfigurationsForRole:error:";
    const char *lookup = "posterDescriptorsForExtensionBundleIdentifier:error:";
    const char *create = "createPosterConfigurationForProviderIdentifier:posterDescriptorIdentifier:role:completion:";
    if (!pb26_responds(store, list) || !pb26_responds(store, lookup) ||
        !pb26_responds(store, create)) return;

    id role = (id)CFSTR("PRPosterRoleLockScreen");
    id error = nil;
    id posters = ((id (*)(id, SEL, id, id *))objc_msgSend)(store, sel_registerName(list), role, &error);
    if (error || !pb26_responds(posters, "count")) {
        fprintf(stderr, "pb26 recovery: lock role unavailable %.200s\n", text_of(error));
        return;
    }
    unsigned long count = ((unsigned long (*)(id, SEL))objc_msgSend)(posters, sel_registerName("count"));
    fprintf(stderr, "pb26 recovery: lock configurations=%lu\n", count);
    if (count) return;

    id provider = (id)CFSTR("com.apple.GradientPoster.GradientPosterExtension");
    id descriptors = ((id (*)(id, SEL, id, id *))objc_msgSend)(store, sel_registerName(lookup), provider, &error);
    if (error || !pb26_responds(descriptors, "firstObject")) {
        fprintf(stderr, "pb26 recovery: system gradient unavailable %.200s\n", text_of(error));
        return;
    }
    id descriptor = ((id (*)(id, SEL))objc_msgSend)(descriptors, sel_registerName("firstObject"));
    const char *key = pb26_responds(descriptor, "descriptorIdentifier") ? "descriptorIdentifier" : "identifier";
    if (!pb26_responds(descriptor, key)) return;
    id identifier = ((id (*)(id, SEL))objc_msgSend)(descriptor, sel_registerName(key));
    if (!identifier) return;

    ((void (*)(id, SEL, id, id, id, void (^)(id, id)))objc_msgSend)(store,
        sel_registerName(create), provider, identifier, role, ^(id path, id failure) {
            fprintf(stderr, "pb26 recovery: native gradient path=%s error=%.200s\n",
                path ? "created" : "missing", text_of(failure));
        });
}

static void pb26_retry_extensions(void *context);

static void pb26_schedule_retry(unsigned attempt)
{
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC),
        dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0),
        (void *)(uintptr_t)attempt, pb26_retry_extensions);
}

static void pb26_retry_extensions(void *context)
{
    unsigned attempt = (unsigned)(uintptr_t)context;
    fprintf(stderr, "pb26 recovery: native store lookup %u\n", attempt);
    Class glue = objc_getClass("PBFPosterExtensionDataStoreXPCServiceGlue");
    if (!pb26_responds((id)glue, "sharedInstance")) {
        if (attempt < 3) pb26_schedule_retry(attempt + 1);
        return;
    }
    id shared = ((id (*)(id, SEL))objc_msgSend)((id)glue, sel_registerName("sharedInstance"));
    if (!pb26_responds(shared, "_dataStoreWithError:")) return;
    id error = nil;
    id store = ((id (*)(id, SEL, id *))objc_msgSend)(shared, sel_registerName("_dataStoreWithError:"), &error);
    if (!store || error || !pb26_responds(store, "knownExtensions") ||
        !pb26_responds(store, "extensionProvider")) {
        fprintf(stderr, "pb26 recovery: store unavailable, error %.200s\n", text_of(error));
        if (attempt < 3) pb26_schedule_retry(attempt + 1);
        return;
    }
    id known = ((id (*)(id, SEL))objc_msgSend)(store, sel_registerName("knownExtensions"));
    unsigned long count = pb26_responds(known, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(known, sel_registerName("count")) : 0;
    fprintf(stderr, "pb26 recovery: attempt %u known extensions %lu\n", attempt, count);
    if (count) {
        if (!sb26_boot_arg_present("songyuan_poster_prewarm=1"))
            pb26_seed_empty_lock_role(store);
        return;
    }
    if (attempt >= 3 || !pb26_responds(store, "updateExtensionsAndNotifyWhenComplete:")) return;
    id provider = ((id (*)(id, SEL))objc_msgSend)(store, sel_registerName("extensionProvider"));
    if (!provider) {
        if (!pb26_responds(store, "_setupExtensionProvider")) return;
        ((void (*)(id, SEL))objc_msgSend)(store, sel_registerName("_setupExtensionProvider"));
    }
    ((void (*)(id, SEL, void (^)(void)))objc_msgSend)(store,
        sel_registerName("updateExtensionsAndNotifyWhenComplete:"), ^{
            fprintf(stderr, "pb26 recovery: native extension refresh completed\n");
            pb26_schedule_retry(attempt + 1);
        });
}
static BOOL pb26_recovery_enabled(void)
{
    if (!sb26_boot_arg_present("songyuan_poster_recover=1") &&
        !sb26_boot_arg_present("songyuan_poster_prewarm=1")) return NO;
    Class dict = objc_getClass("NSDictionary");
    id version = ((id (*)(id, SEL, id))objc_msgSend)((id)dict,
        sel_registerName("dictionaryWithContentsOfFile:"), (id)CFSTR("/System/Library/CoreServices/SystemVersion.plist"));
    id build = ((id (*)(id, SEL, id))objc_msgSend)(version, sel_registerName("objectForKey:"), (id)CFSTR("ProductBuildVersion"));
    return build && ((BOOL (*)(id, SEL, id))objc_msgSend)(build,
        sel_registerName("isEqualToString:"), (id)CFSTR("23G90"));
}

/* Prewarm via the native client so PosterBoard gets the same role setup
 * request that the normal SpringBoard wallpaper lifecycle sends. */
static void
pb26_prewarm(void *context)
{
    (void)context;
    Class cls = objc_getClass("PRSService");
    SEL prewarm = sel_registerName("prewarmWithCompletion:");
    Method method = cls ? class_getInstanceMethod(cls, prewarm) : NULL;
    char result[8] = "";
    char callback[8] = "";
    if (method) {
        method_getReturnType(method, result, sizeof(result));
        method_getArgumentType(method, 2, callback, sizeof(callback));
    }
    if (!method || method_getNumberOfArguments(method) != 3 ||
        strcmp(result, "v") || strcmp(callback, "@?")) {
        fprintf(stderr, "pb26 recovery: PRSService prewarm ABI unavailable\n");
        return;
    }
    id allocated = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc"));
    id service = ((id (*)(id, SEL))objc_msgSend)(allocated, sel_registerName("init"));
    if (!service) return;
    fprintf(stderr, "pb26 recovery: requesting native SpringBoard prewarm\n");
    ((void (*)(id, SEL, void (^)(void)))objc_msgSend)(service, prewarm, ^{
        fprintf(stderr, "pb26 recovery: native SpringBoard prewarm answered\n");
        ((void (*)(id, SEL))objc_msgSend)(service, sel_registerName("release"));
    });
}

/* ExtensionKit query fallback when in-process discovery omits posterkit.provider. */

static id
pb26_ls_fallback_identities(id query, id point)
{
    if (!point || !pb26_responds(point, "UTF8String")) return nil;
    if (strcmp(text_of(point), "com.apple.posterkit.provider") != 0) return nil;
    Class epCls = objc_getClass("LSExtensionPointRecord");
    Class aeCls = objc_getClass("LSApplicationExtensionRecord");
    Class idCls = objc_getClass("_EXExtensionIdentity");
    Class arrCls = objc_getClass("NSMutableArray");
    if (!epCls || !aeCls || !idCls || !arrCls) return nil;
    id err = nil;
    id ep = ((id (*)(id, SEL, id, unsigned int, id *))objc_msgSend)(
        ((id (*)(id, SEL))objc_msgSend)((id)epCls, sel_registerName("alloc")),
        sel_registerName("initWithIdentifier:platform:error:"), point, 2u, &err);
    if (!ep) return nil;
    id en = ((id (*)(id, SEL, id, unsigned long long))objc_msgSend)(
        (id)aeCls, sel_registerName("enumeratorWithExtensionPointRecord:options:"), ep, 0ULL);
    id out = ((id (*)(id, SEL))objc_msgSend)((id)arrCls, sel_registerName("array"));
    if (en && out) {
        SEL nextObj = sel_registerName("nextObject");
        SEL matchesSel = sel_registerName("matchesRecord:");
        SEL initRec = sel_registerName("initWithApplicationExtensionRecord:");
        SEL addObj = sel_registerName("addObject:");
        SEL rel = sel_registerName("release");
        BOOL canMatch = pb26_responds(query, "matchesRecord:");
        id rec = nil;
        while ((rec = ((id (*)(id, SEL))objc_msgSend)(en, nextObj)) != nil) {
            if (canMatch && !((BOOL (*)(id, SEL, id))objc_msgSend)(query, matchesSel, rec)) continue;
            id ext = ((id (*)(id, SEL, id))objc_msgSend)(
                ((id (*)(id, SEL))objc_msgSend)((id)idCls, sel_registerName("alloc")), initRec, rec);
            if (ext) {
                ((void (*)(id, SEL, id))objc_msgSend)(out, addObj, ext);
                ((void (*)(id, SEL))objc_msgSend)(ext, rel);
            }
        }
    }
    ((void (*)(id, SEL))objc_msgSend)(ep, sel_registerName("release"));
    return out;
}

static id
pb26_ls_fallback_for_queries(id queries)
{
    id first = pb26_responds(queries, "firstObject") ?
        ((id (*)(id, SEL))objc_msgSend)(queries, sel_registerName("firstObject")) : nil;
    id point = first && pb26_responds(first, "extensionPointIdentifier") ?
        ((id (*)(id, SEL))objc_msgSend)(first, sel_registerName("extensionPointIdentifier")) : nil;
    if (!first || !point) return nil;
    id fallback = pb26_ls_fallback_identities(first, point);
    unsigned long fbCount = pb26_responds(fallback, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(fallback, sel_registerName("count")) : 0;
    if (fbCount > 0) {
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 12) {
            fprintf(stderr, "pb26 recovery: LS fallback supplied %lu identities for %.100s\n", fbCount, text_of(point));
        }
        return fallback;
    }
    return nil;
}

static id (*pb26_execute_queries)(id, SEL, id);
static id (*pb26_execute_query)(id, SEL, id);
static void (*pb26_execute_queries_cb)(id, SEL, id, void (^)(id));
static void (*pb26_execute_query_cb)(id, SEL, id, void (^)(id));
static id (*pb26_inst_identities)(id, SEL);
static id (*pb26_inst_extensions)(id, SEL);
static id (*pb26_req_host_ent)(id, SEL);
static id (*pb26_ext_point_cfg)(id, SEL);
static id pb26_cached_poster_req;
static id pb26_cached_poster_cfg;

static id
pb26_trace_ext_point_cfg(id self, SEL selector)
{
    id cfg = pb26_ext_point_cfg ? pb26_ext_point_cfg(self, selector) : nil;
    if (cfg) return cfg;
    id point = pb26_responds(self, "extensionPointIdentifier") ?
        ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("extensionPointIdentifier")) : nil;
    if (!point || strcmp(text_of(point), "com.apple.posterkit.provider") != 0) return nil;
    if (!pb26_cached_poster_cfg) {
        Class epCls = objc_getClass("LSExtensionPointRecord");
        id err = nil;
        id ep = epCls ? ((id (*)(id, SEL, id, unsigned int, id *))objc_msgSend)(
            ((id (*)(id, SEL))objc_msgSend)((id)epCls, sel_registerName("alloc")),
            sel_registerName("initWithIdentifier:platform:error:"), point, 2u, &err) : nil;
        id sdk = ep ? ((id (*)(id, SEL))objc_msgSend)(ep, sel_registerName("SDKDictionary")) : nil;
        id raw = sdk && pb26_responds(sdk, "_expensiveDictionaryRepresentation") ?
            ((id (*)(id, SEL))objc_msgSend)(sdk, sel_registerName("_expensiveDictionaryRepresentation")) : sdk;
        id exCfg = raw && pb26_responds(raw, "objectForKey:") ?
            ((id (*)(id, SEL, id))objc_msgSend)(raw, sel_registerName("objectForKey:"), (id)CFSTR("EXExtensionPointConfiguration")) : nil;
        if (exCfg) {
            pb26_cached_poster_cfg = ((id (*)(id, SEL))objc_msgSend)(exCfg, sel_registerName("retain"));
            fprintf(stderr, "pb26 recovery: loaded EXExtensionPointConfiguration for com.apple.posterkit.provider\n");
        }
        if (ep) ((void (*)(id, SEL))objc_msgSend)(ep, sel_registerName("release"));
    }
    return pb26_cached_poster_cfg;
}
static struct {
    Class cls;
    id (*orig)(id, SEL);
} pb26_req_host_origs[16];
static unsigned pb26_req_host_orig_count;

static id
pb26_trace_req_host_ent(id self, SEL selector)
{
    id point = pb26_responds(self, "extensionPointIdentifier") ?
        ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("extensionPointIdentifier")) : nil;
    if (point && strcmp(text_of(point), "com.apple.posterkit.provider") == 0) {
        if (!pb26_cached_poster_req) {
            Class dictCls = objc_getClass("NSDictionary");
            if (dictCls) {
                pb26_cached_poster_req = ((id (*)(id, SEL))objc_msgSend)(
                    ((id (*)(id, SEL))objc_msgSend)((id)dictCls, sel_registerName("alloc")),
                    sel_registerName("init"));
            }
        }
        if (pb26_cached_poster_req) return pb26_cached_poster_req;
    }
    Class cls = object_getClass(self);
    for (Class c = cls; c; c = class_getSuperclass(c)) {
        for (unsigned i = 0; i < pb26_req_host_orig_count; i++) {
            if (pb26_req_host_origs[i].cls == c && pb26_req_host_origs[i].orig) {
                return pb26_req_host_origs[i].orig(self, selector);
            }
        }
    }
    return pb26_req_host_ent ? pb26_req_host_ent(self, selector) : nil;
}

static id
pb26_trace_queries(id self, SEL selector, id queries)
{
    id result = pb26_execute_queries(self, selector, queries);
    unsigned long count = pb26_responds(result, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
    if (count == 0) {
        id fb = pb26_ls_fallback_for_queries(queries);
        if (fb) return fb;
    }
    return result;
}

static id
pb26_trace_query(id self, SEL selector, id query)
{
    id result = pb26_execute_query(self, selector, query);
    unsigned long count = pb26_responds(result, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
    if (count == 0 && query) {
        id point = pb26_responds(query, "extensionPointIdentifier") ?
            ((id (*)(id, SEL))objc_msgSend)(query, sel_registerName("extensionPointIdentifier")) : nil;
        id fb = point ? pb26_ls_fallback_identities(query, point) : nil;
        if (fb && ((unsigned long (*)(id, SEL))objc_msgSend)(fb, sel_registerName("count")) > 0) return fb;
    }
    return result;
}

static void
pb26_trace_queries_cb(id self, SEL selector, id queries, void (^cb)(id))
{
    id qcopy = queries ? ((id (*)(id, SEL))objc_msgSend)(queries, sel_registerName("retain")) : nil;
    pb26_execute_queries_cb(self, selector, queries, ^(id result) {
        unsigned long count = pb26_responds(result, "count") ?
            ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
        if (count == 0 && qcopy) {
            id fb = pb26_ls_fallback_for_queries(qcopy);
            if (fb) result = fb;
        }
        if (qcopy) ((void (*)(id, SEL))objc_msgSend)(qcopy, sel_registerName("release"));
        if (cb) cb(result);
    });
}

static void
pb26_trace_query_cb(id self, SEL selector, id query, void (^cb)(id))
{
    id qcopy = query ? ((id (*)(id, SEL))objc_msgSend)(query, sel_registerName("retain")) : nil;
    pb26_execute_query_cb(self, selector, query, ^(id result) {
        unsigned long count = pb26_responds(result, "count") ?
            ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
        if (count == 0 && qcopy) {
            id point = pb26_responds(qcopy, "extensionPointIdentifier") ?
                ((id (*)(id, SEL))objc_msgSend)(qcopy, sel_registerName("extensionPointIdentifier")) : nil;
            id fb = point ? pb26_ls_fallback_identities(qcopy, point) : nil;
            if (fb && ((unsigned long (*)(id, SEL))objc_msgSend)(fb, sel_registerName("count")) > 0) result = fb;
        }
        if (qcopy) ((void (*)(id, SEL))objc_msgSend)(qcopy, sel_registerName("release"));
        if (cb) cb(result);
    });
}

static id
pb26_trace_inst_identities(id self, SEL selector)
{
    id result = pb26_inst_identities(self, selector);
    unsigned long count = pb26_responds(result, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
    if (count == 0 && pb26_responds(self, "queries")) {
        id qs = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("queries"));
        id fb = pb26_ls_fallback_for_queries(qs);
        if (fb) return fb;
    }
    return result;
}

static id
pb26_trace_inst_extensions(id self, SEL selector)
{
    id result = pb26_inst_extensions(self, selector);
    unsigned long count = pb26_responds(result, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(result, sel_registerName("count")) : 0;
    if (count == 0 && pb26_responds(self, "queries")) {
        id qs = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("queries"));
        id fb = pb26_ls_fallback_for_queries(qs);
        if (fb) return fb;
    }
    return result;
}

static id (*pb26_rbs_args)(id, SEL);
static void (*pb26_rbs_set_args)(id, SEL, id);
static id pb26_rewrite_launch_args(id ctx, id args, const char *tag);
static id pb26_trace_rbs_args(id self, SEL selector);
static void pb26_trace_rbs_set_args(id self, SEL selector, id args);

static void
pb26_install_query_fallback(void)
{
    if (!objc_getClass("_EXExtensionIdentity")) {
        dlopen("/System/Library/Frameworks/ExtensionFoundation.framework/ExtensionFoundation", RTLD_LAZY);
    }
    Class controller = objc_getClass("_EXQueryController");
    if (!controller) return;
    Method m;
    if ((m = class_getClassMethod(controller, sel_registerName("executeQueries:"))))
        pb26_execute_queries = (id (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_trace_queries);
    if ((m = class_getClassMethod(controller, sel_registerName("executeQuery:"))))
        pb26_execute_query = (id (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_trace_query);
    if ((m = class_getClassMethod(controller, sel_registerName("executeQueries:completionHandler:"))))
        pb26_execute_queries_cb = (void (*)(id, SEL, id, void (^)(id)))method_setImplementation(m, (IMP)pb26_trace_queries_cb);
    if ((m = class_getClassMethod(controller, sel_registerName("executeQuery:completionHandler:"))))
        pb26_execute_query_cb = (void (*)(id, SEL, id, void (^)(id)))method_setImplementation(m, (IMP)pb26_trace_query_cb);
    if ((m = class_getInstanceMethod(controller, sel_registerName("extensionIdentities"))))
        pb26_inst_identities = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_inst_identities);
    if ((m = class_getInstanceMethod(controller, sel_registerName("extensions"))))
        pb26_inst_extensions = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_inst_extensions);
    Class idCls = objc_getClass("_EXExtensionIdentity");
    if (idCls && (m = class_getInstanceMethod(idCls, sel_registerName("extensionPointConfiguration"))))
        pb26_ext_point_cfg = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_ext_point_cfg);
    SEL reqSel = sel_registerName("requiredHostEntitlements");
    if (idCls && (m = class_getInstanceMethod(idCls, reqSel))) {
        pb26_req_host_ent = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_req_host_ent);
        if (pb26_req_host_orig_count < 16) {
            pb26_req_host_origs[pb26_req_host_orig_count].cls = idCls;
            pb26_req_host_origs[pb26_req_host_orig_count].orig = pb26_req_host_ent;
            pb26_req_host_orig_count++;
        }
    }
    unsigned int clsCount = 0;
    Class *allClasses = objc_copyClassList(&clsCount);
    unsigned reqHooks = pb26_req_host_ent != NULL ? 1 : 0;
    if (allClasses) {
        for (unsigned int i = 0; i < clsCount; i++) {
            Class c = allClasses[i];
            if (c == idCls) continue;
            BOOL isSub = NO;
            for (Class sup = class_getSuperclass(c); sup; sup = class_getSuperclass(sup)) {
                if (sup == idCls) { isSub = YES; break; }
            }
            if (!isSub) {
                const char *img = class_getImageName(c);
                if (!img || !strstr(img, "ExtensionFoundation")) continue;
            }
            unsigned int mc = 0;
            Method *methods = class_copyMethodList(c, &mc);
            if (!methods) continue;
            for (unsigned int j = 0; j < mc; j++) {
                if (method_getName(methods[j]) == reqSel) {
                    id (*orig)(id, SEL) = (id (*)(id, SEL))method_setImplementation(
                        methods[j], (IMP)pb26_trace_req_host_ent);
                    if (pb26_req_host_orig_count < 16) {
                        pb26_req_host_origs[pb26_req_host_orig_count].cls = c;
                        pb26_req_host_origs[pb26_req_host_orig_count].orig = orig;
                        pb26_req_host_orig_count++;
                    }
                    reqHooks++;
                    break;
                }
            }
            free(methods);
        }
        free(allClasses);
    }
    fprintf(stderr, "pb26 recovery: ExtensionKit query fallback installed in %s (cls=%d inst=%d req=%u)\n",
        getprogname() ? getprogname() : "?",
        pb26_execute_queries != NULL, pb26_inst_identities != NULL, reqHooks);
    Class lc = objc_getClass("RBSLaunchContext");
    if (lc) {
        if (!pb26_rbs_args && (m = class_getInstanceMethod(lc, sel_registerName("arguments"))))
            pb26_rbs_args = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_rbs_args);
        if (!pb26_rbs_set_args && (m = class_getInstanceMethod(lc, sel_registerName("setArguments:"))))
            pb26_rbs_set_args = (void (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_trace_rbs_set_args);
    }
}

static id (*pb26_rb_exec_launch)(id, SEL, id, id, id, id *);
static BOOL (*pb26_rb_cfg_ext)(id, SEL, id, id *);
static BOOL (*pb26_rb_has_ent)(id, SEL, id);
static BOOL (*pb26_rb_has_dom)(id, SEL, unsigned long long);

static BOOL
pb26_trace_rb_has_ent(id self, SEL selector, id ent)
{
    BOOL ok = pb26_rb_has_ent(self, selector, ent);
    if (!ok && ent) {
        const char *name = text_of(ent);
        if (name && (strstr(name, "poster") || strstr(name, "extension") || strstr(name, "launch"))) {
            BOOL isPosterHost = pb26_rb_has_ent(self, selector, (id)CFSTR("com.apple.runningboard.posterkit.host"));
            static unsigned logged;
            if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 16) {
                fprintf(stderr, "pb26 rb ent denied: ent=%.100s posterHost=%d client=%.80s\n",
                    name, isPosterHost, text_of(self));
            }
            if (isPosterHost && (!strcmp(name, "com.apple.extensionkit.host.extension-point-identifiers") ||
                !strcmp(name, "com.apple.private.extensionkit.extension-management"))) {
                return YES;
            }
        }
    }
    return ok;
}

static BOOL
pb26_trace_rb_has_dom(id self, SEL selector, unsigned long long dom)
{
    BOOL ok = pb26_rb_has_dom(self, selector, dom);
    if (!ok && pb26_rb_has_ent &&
        pb26_rb_has_ent(self, sel_registerName("rb_hasEntitlement:"), (id)CFSTR("com.apple.runningboard.posterkit.host"))) {
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 16) {
            fprintf(stderr, "pb26 rb dom denied: dom=%#llx client=%.80s\n", dom, text_of(self));
        }
    }
    return ok;
}

static void
pb26_force_ctx_ext_type8(id ctx, const char *tag)
{
    if (!ctx) return;
    id env = pb26_responds(ctx, "environment") ?
        ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("environment")) : nil;
    id aenv = pb26_responds(ctx, "_additionalEnvironment") ?
        ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("_additionalEnvironment")) : nil;
    id src = env ? env : aenv;
    id m = src && pb26_responds(src, "mutableCopy") ?
        ((id (*)(id, SEL))objc_msgSend)(src, sel_registerName("mutableCopy")) :
        ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSMutableDictionary"), sel_registerName("dictionary"));
    if (!m) return;
    ((void (*)(id, SEL, id, id))objc_msgSend)(m, sel_registerName("setObject:forKey:"),
        (id)CFSTR("8"), (id)CFSTR("EXTENSION_KIT_EXTENSION_TYPE"));
    int s1 = pb26_responds(ctx, "setEnvironment:");
    int s2 = pb26_responds(ctx, "_setAdditionalEnvironment:");
    int s3 = pb26_responds(ctx, "set_additionalEnvironment:");
    if (s1) ((void (*)(id, SEL, id))objc_msgSend)(ctx, sel_registerName("setEnvironment:"), m);
    if (s2) ((void (*)(id, SEL, id))objc_msgSend)(ctx, sel_registerName("_setAdditionalEnvironment:"), m);
    if (s3) ((void (*)(id, SEL, id))objc_msgSend)(ctx, sel_registerName("set_additionalEnvironment:"), m);
    static unsigned setLogged;
    if (__atomic_fetch_add(&setLogged, 1, __ATOMIC_RELAXED) < 6) {
        fprintf(stderr, "pb26 rb %s set extType=8 (env=%d aenv=%d s_add=%d)\n", tag, s1, s2, s3);
    }
    ((void (*)(id, SEL))objc_msgSend)(m, sel_registerName("release"));
    if (pb26_responds(ctx, "arguments") && pb26_responds(ctx, "setArguments:")) {
        id curArgs = ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("arguments"));
        id newArgs = pb26_rewrite_launch_args(ctx, curArgs, tag);
        if (newArgs && newArgs != curArgs) {
            ((void (*)(id, SEL, id))objc_msgSend)(ctx, sel_registerName("setArguments:"), newArgs);
        }
    }
}

static id
pb26_trace_rb_exec_launch(id self, SEL selector, id req, id existing, id reqId, id *errOut)
{
    if (req && pb26_responds(req, "context")) {
        id ctx = ((id (*)(id, SEL))objc_msgSend)(req, sel_registerName("context"));
        const char *rstr = text_of(reqId);
        if (ctx && rstr && strstr(rstr, "Poster")) {
            pb26_force_ctx_ext_type8(ctx, "exec");
        }
    }
    id res = pb26_rb_exec_launch(self, selector, req, existing, reqId, errOut);
    if (!res && errOut && *errOut) {
        const char *desc = text_of(*errOut);
        if (desc && (strstr(desc, "not authorized") || strstr(desc, "poster") || strstr(desc, "Poster"))) {
            static unsigned logged;
            if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 12) {
                fprintf(stderr, "pb26 rb launch failed: req=%.120s err=%.200s\n", text_of(req), desc);
            }
        }
    }
    return res;
}

static BOOL
pb26_trace_rb_cfg_ext(id self, SEL selector, id ctx, id *errOut)
{
    BOOL ok = pb26_rb_cfg_ext(self, selector, ctx, errOut);
    if (ok && ctx) {
        id ident = pb26_responds(ctx, "identity") ?
            ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("identity")) : nil;
        const char *idstr = text_of(ident);
        if (idstr && strstr(idstr, "Poster")) {
            id env = pb26_responds(ctx, "environment") ?
                ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("environment")) : nil;
            id cur = env && pb26_responds(env, "objectForKey:") ?
                ((id (*)(id, SEL, id))objc_msgSend)(env, sel_registerName("objectForKey:"), (id)CFSTR("EXTENSION_KIT_EXTENSION_TYPE")) : nil;
            static unsigned okLogged;
            if (__atomic_fetch_add(&okLogged, 1, __ATOMIC_RELAXED) < 8) {
                fprintf(stderr, "pb26 rb ext cfg ok: id=%.80s extType=%s\n",
                    idstr, cur ? text_of(cur) : "(null)");
            }
            if (!cur || strcmp(text_of(cur), "8") != 0) {
                pb26_force_ctx_ext_type8(ctx, "cfg");
            }
        }
    }
    if (!ok && errOut && *errOut) {
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 12) {
            fprintf(stderr, "pb26 rb ext cfg failed: ctx=%.120s err=%.200s\n", text_of(ctx), text_of(*errOut));
        }
    }
    return ok;
}

static BOOL (*pb26_rb_ent_has)(id, SEL, id);
static BOOL (*pb26_rb_ent_dom)(id, SEL, unsigned long long);
static id (*pb26_rb_err_init)(id, SEL, id, long, id);

static BOOL
pb26_trace_rb_ent_has(id self, SEL selector, id ent)
{
    BOOL ok = pb26_rb_ent_has(self, selector, ent);
    if (!ok && ent) {
        const char *name = text_of(ent);
        if (name && (strstr(name, "poster") || strstr(name, "extension") || strstr(name, "launch"))) {
            BOOL isPosterHost = pb26_rb_ent_has(self, selector, (id)CFSTR("com.apple.runningboard.posterkit.host"));
            if (isPosterHost) {
                static unsigned logged;
                if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 16) {
                    fprintf(stderr, "pb26 RBEntitlements denied: ent=%.100s posterHost=1\n", name);
                }
                if (!strcmp(name, "com.apple.extensionkit.host.extension-point-identifiers") ||
                    !strcmp(name, "com.apple.private.extensionkit.extension-management") ||
                    !strcmp(name, "com.apple.runningboard.launch_extensions") ||
                    !strcmp(name, "com.apple.runningboard.extensionkit")) {
                    return YES;
                }
            }
        }
    }
    return ok;
}

static BOOL
pb26_trace_rb_ent_dom(id self, SEL selector, unsigned long long dom)
{
    BOOL ok = pb26_rb_ent_dom(self, selector, dom);
    if (!ok && pb26_rb_ent_has &&
        pb26_rb_ent_has(self, sel_registerName("rb_hasEntitlement:"), (id)CFSTR("com.apple.runningboard.posterkit.host"))) {
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 16) {
            fprintf(stderr, "pb26 RBEntitlements dom denied: dom=%#llx posterHost=1\n", dom);
        }
    }
    return ok;
}

static id
pb26_trace_rb_err_init(id self, SEL selector, id domain, long code, id userInfo)
{
    id err = pb26_rb_err_init(self, selector, domain, code, userInfo);
    if (domain && code == 1 && strcmp(text_of(domain), "RBSServiceErrorDomain") == 0) {
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 6) {
            void *frames[12];
            int n = backtrace(frames, 12);
            fprintf(stderr, "pb26 rb RBSServiceErrorDomain code=1 info=%.160s stack:", text_of(userInfo));
            for (int i = 1; i < n; i++) {
                Dl_info info;
                if (dladdr(frames[i], &info) && info.dli_fname) {
                    const char *base = strrchr(info.dli_fname, '/');
                    fprintf(stderr, " %s+%#lx", base ? base + 1 : info.dli_fname,
                        (unsigned long)((uintptr_t)frames[i] - (uintptr_t)info.dli_fbase));
                }
            }
            fprintf(stderr, "\n");
        }
    }
    return err;
}

static id (*pb26_rbs_env)(id, SEL);
static id (*pb26_rbs_aenv)(id, SEL);

static id
pb26_wrap_poster_env(id ctx, id dict)
{
    if (!dict || !ctx) return dict;
    id ident = pb26_responds(ctx, "identity") ?
        ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("identity")) : nil;
    const char *idstr = text_of(ident);
    if (!idstr || !strstr(idstr, "Poster")) return dict;
    id cur = pb26_responds(dict, "objectForKey:") ?
        ((id (*)(id, SEL, id))objc_msgSend)(dict, sel_registerName("objectForKey:"), (id)CFSTR("EXTENSION_KIT_EXTENSION_TYPE")) : nil;
    if (cur && strcmp(text_of(cur), "8") == 0) return dict;
    id m = pb26_responds(dict, "mutableCopy") ?
        ((id (*)(id, SEL))objc_msgSend)(dict, sel_registerName("mutableCopy")) : nil;
    if (!m) return dict;
    ((void (*)(id, SEL, id, id))objc_msgSend)(m, sel_registerName("setObject:forKey:"),
        (id)CFSTR("8"), (id)CFSTR("EXTENSION_KIT_EXTENSION_TYPE"));
    return ((id (*)(id, SEL))objc_msgSend)(m, sel_registerName("autorelease"));
}

static id
pb26_trace_rbs_env(id self, SEL selector)
{
    return pb26_wrap_poster_env(self, pb26_rbs_env(self, selector));
}

static id
pb26_trace_rbs_aenv(id self, SEL selector)
{
    return pb26_wrap_poster_env(self, pb26_rbs_aenv(self, selector));
}

static id
pb26_rewrite_launch_args(id ctx, id args, const char *tag)
{
    if (!args || !pb26_responds(args, "count")) return args;
    id ident = ctx && pb26_responds(ctx, "identity") ?
        ((id (*)(id, SEL))objc_msgSend)(ctx, sel_registerName("identity")) : nil;
    const char *idstr = text_of(ident);
    unsigned long n = ((unsigned long (*)(id, SEL))objc_msgSend)(args, sel_registerName("count"));
    SEL objAt = sel_registerName("objectAtIndex:");
    for (unsigned long i = 0; i + 1 < n; i++) {
        id k = ((id (*)(id, SEL, unsigned long))objc_msgSend)(args, objAt, i);
        if (strcmp(text_of(k), "-LaunchArguments") != 0) continue;
        id b64 = ((id (*)(id, SEL, unsigned long))objc_msgSend)(args, objAt, i + 1);
        Class dataCls = objc_getClass("NSData");
        Class jsonCls = objc_getClass("NSJSONSerialization");
        Class numCls = objc_getClass("NSNumber");
        if (!dataCls || !jsonCls || !numCls) break;
        id raw = ((id (*)(id, SEL, id, unsigned long))objc_msgSend)(
            ((id (*)(id, SEL))objc_msgSend)((id)dataCls, sel_registerName("alloc")),
            sel_registerName("initWithBase64EncodedString:options:"), b64, 0UL);
        if (!raw) break;
        id err = nil;
        id obj = ((id (*)(id, SEL, id, unsigned long, id *))objc_msgSend)(
            (id)jsonCls, sel_registerName("JSONObjectWithData:options:error:"), raw, 1UL, &err);
        ((void (*)(id, SEL))objc_msgSend)(raw, sel_registerName("release"));
        if (!obj || !pb26_responds(obj, "setObject:forKey:")) break;
        id svc = ((id (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName("objectForKey:"), (id)CFSTR("serviceName"));
        const char *sstr = svc ? text_of(svc) : NULL;
        if ((!idstr || !strstr(idstr, "Poster")) && (!sstr || !strstr(sstr, "Poster"))) break;
        id curType = ((id (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName("objectForKey:"), (id)CFSTR("type"));
        if (curType && strcmp(text_of(curType), "8") == 0) break;
        id eight = ((id (*)(id, SEL, int))objc_msgSend)((id)numCls, sel_registerName("numberWithInt:"), 8);
        ((void (*)(id, SEL, id, id))objc_msgSend)(obj, sel_registerName("setObject:forKey:"), eight, (id)CFSTR("type"));
        id outData = ((id (*)(id, SEL, id, unsigned long, id *))objc_msgSend)(
            (id)jsonCls, sel_registerName("dataWithJSONObject:options:error:"), obj, 0UL, &err);
        if (!outData) break;
        id outB64 = ((id (*)(id, SEL, unsigned long))objc_msgSend)(outData, sel_registerName("base64EncodedStringWithOptions:"), 0UL);
        if (!outB64) break;
        id margs = ((id (*)(id, SEL))objc_msgSend)(args, sel_registerName("mutableCopy"));
        if (margs) {
            ((void (*)(id, SEL, unsigned long, id))objc_msgSend)(margs, sel_registerName("replaceObjectAtIndex:withObject:"), i + 1, outB64);
            static unsigned argLogged;
            if (__atomic_fetch_add(&argLogged, 1, __ATOMIC_RELAXED) < 6) {
                fprintf(stderr, "pb26 %s args set type=8 for %.80s\n", tag, sstr ? sstr : (idstr ? idstr : "?"));
            }
            return ((id (*)(id, SEL))objc_msgSend)(margs, sel_registerName("autorelease"));
        }
        break;
    }
    return args;
}

static id
pb26_trace_rbs_args(id self, SEL selector)
{
    return pb26_rewrite_launch_args(self, pb26_rbs_args(self, selector), "rb-get");
}

static void
pb26_trace_rbs_set_args(id self, SEL selector, id args)
{
    pb26_rbs_set_args(self, selector, pb26_rewrite_launch_args(self, args, "rbs-set"));
}

static id (*pb26_rb_job_launch)(id, SEL, id, id, id *);
static void pb26_force_ctx_ext_type8(id ctx, const char *tag);

static id
pb26_trace_rb_job_launch(id self, SEL selector, id ident, id ctx, id *errOut)
{
    const char *idstr = ident ? text_of(ident) : NULL;
    if (ctx && idstr && strstr(idstr, "Poster")) {
        pb26_force_ctx_ext_type8(ctx, "job");
    }
    return pb26_rb_job_launch(self, selector, ident, ctx, errOut);
}

static void
pb26_install_rb_hooks(void)
{
    Class lm = objc_getClass("RBLaunchManager");
    Class dp = objc_getClass("RBExtensionDataProvider");
    Class cc = objc_getClass("RBConnectionClient");
    Class re = objc_getClass("RBEntitlements");
    Class ne = objc_getClass("NSError");
    Method m;
    if (lm && (m = class_getInstanceMethod(lm, sel_registerName("executeLaunchRequest:existingProcess:requestIdentity:withError:"))))
        pb26_rb_exec_launch = (id (*)(id, SEL, id, id, id, id *))method_setImplementation(m, (IMP)pb26_trace_rb_exec_launch);
    if (dp && (m = class_getInstanceMethod(dp, sel_registerName("configureLaunchContext:error:"))))
        pb26_rb_cfg_ext = (BOOL (*)(id, SEL, id, id *))method_setImplementation(m, (IMP)pb26_trace_rb_cfg_ext);
    if (cc && (m = class_getInstanceMethod(cc, sel_registerName("rb_hasEntitlement:"))))
        pb26_rb_has_ent = (BOOL (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_trace_rb_has_ent);
    if (cc && (m = class_getInstanceMethod(cc, sel_registerName("rb_hasEntitlementDomain:"))))
        pb26_rb_has_dom = (BOOL (*)(id, SEL, unsigned long long))method_setImplementation(m, (IMP)pb26_trace_rb_has_dom);
    if (re && (m = class_getInstanceMethod(re, sel_registerName("rb_hasEntitlement:"))))
        pb26_rb_ent_has = (BOOL (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_trace_rb_ent_has);
    if (re && (m = class_getInstanceMethod(re, sel_registerName("rb_hasEntitlementDomain:"))))
        pb26_rb_ent_dom = (BOOL (*)(id, SEL, unsigned long long))method_setImplementation(m, (IMP)pb26_trace_rb_ent_dom);
    if (ne && (m = class_getInstanceMethod(ne, sel_registerName("initWithDomain:code:userInfo:"))))
        pb26_rb_err_init = (id (*)(id, SEL, id, long, id))method_setImplementation(m, (IMP)pb26_trace_rb_err_init);
    Class lc = objc_getClass("RBSLaunchContext");
    if (lc && !pb26_rbs_env && (m = class_getInstanceMethod(lc, sel_registerName("environment"))))
        pb26_rbs_env = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_rbs_env);
    if (lc && !pb26_rbs_aenv && (m = class_getInstanceMethod(lc, sel_registerName("_additionalEnvironment"))))
        pb26_rbs_aenv = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_trace_rbs_aenv);
    Class jm = objc_getClass("RBLaunchdJobManager");
    if (jm && (m = class_getInstanceMethod(jm, sel_registerName("createAndLaunchWithIdentity:context:error:"))))
        pb26_rb_job_launch = (id (*)(id, SEL, id, id, id *))method_setImplementation(m, (IMP)pb26_trace_rb_job_launch);
    fprintf(stderr, "pb26 recovery: runningboardd hooks installed (lm=%d dp=%d jm=%d cc=%d/%d re=%d/%d err=%d)\n",
        pb26_rb_exec_launch != NULL, pb26_rb_cfg_ext != NULL, pb26_rb_job_launch != NULL,
        pb26_rb_has_ent != NULL, pb26_rb_has_dom != NULL,
        pb26_rb_ent_has != NULL, pb26_rb_ent_dom != NULL, pb26_rb_err_init != NULL);
}

static char pb26_initial_ext_type[32] = "(unset)";

static int
pb26_b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static char *
pb26_rewrite_b64_type8_c(const char *in)
{
    static const char b64t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t len = strlen(in);
    if (len < 8 || len > 4096 || (len % 4) != 0) return NULL;
    size_t maxd = (len / 4) * 3;
    unsigned char *dec = malloc(maxd + 1);
    if (!dec) return NULL;
    size_t dlen = 0;
    for (size_t i = 0; i < len; i += 4) {
        int a = pb26_b64_val((unsigned char)in[i]);
        int b = pb26_b64_val((unsigned char)in[i + 1]);
        int c = in[i + 2] == '=' ? 0 : pb26_b64_val((unsigned char)in[i + 2]);
        int d = in[i + 3] == '=' ? 0 : pb26_b64_val((unsigned char)in[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) { free(dec); return NULL; }
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        dec[dlen++] = (unsigned char)(v >> 16);
        if (in[i + 2] != '=') dec[dlen++] = (unsigned char)(v >> 8);
        if (in[i + 3] != '=') dec[dlen++] = (unsigned char)v;
    }
    dec[dlen] = '\0';
    char *hit = strstr((char *)dec, "\"type\":1");
    if (!hit || (hit[8] != ',' && hit[8] != '}')) { free(dec); return NULL; }
    hit[7] = '8';
    char *out = malloc(((dlen + 2) / 3) * 4 + 1);
    if (!out) { free(dec); return NULL; }
    size_t olen = 0;
    for (size_t i = 0; i < dlen; i += 3) {
        uint32_t v = ((uint32_t)dec[i] << 16) |
            (i + 1 < dlen ? ((uint32_t)dec[i + 1] << 8) : 0) |
            (i + 2 < dlen ? (uint32_t)dec[i + 2] : 0);
        out[olen++] = b64t[(v >> 18) & 63];
        out[olen++] = b64t[(v >> 12) & 63];
        out[olen++] = (i + 1 < dlen) ? b64t[(v >> 6) & 63] : '=';
        out[olen++] = (i + 2 < dlen) ? b64t[v & 63] : '=';
    }
    out[olen] = '\0';
    free(dec);
    return out;
}

static char pb26_seed_status[96] = "not-run";

static void
pb26_seed_ui_running_extension(void)
{
    static int seeded;
    if (seeded) return;
    seeded = 1;
    dlopen("/System/Library/Frameworks/ExtensionKit.framework/ExtensionKit", RTLD_LAZY);
    Class uiCls = objc_getClass("ExtensionKit._EXRunningUIExtension");
    Class baseCls = uiCls ? class_getSuperclass(uiCls) : objc_getClass("_EXExtensionIdentity");
    if (!baseCls || !uiCls) {
        snprintf(pb26_seed_status, sizeof(pb26_seed_status), "cls-missing(b=%p,u=%p)", (void *)baseCls, (void *)uiCls);
        return;
    }
    Dl_info info;
    if (!dladdr((const void *)baseCls, &info) || !info.dli_fbase) {
        snprintf(pb26_seed_status, sizeof(pb26_seed_status), "dladdr-fail");
        return;
    }
    uintptr_t fbase = (uintptr_t)info.dli_fbase;
    int64_t *pred = (int64_t *)(fbase + 0x68160860);
    id *slot = (id *)(fbase + 0x681607a8);
    if (__atomic_load_n(pred, __ATOMIC_ACQUIRE) == -1 && *slot != nil) {
        snprintf(pb26_seed_status, sizeof(pb26_seed_status), "already:%s", object_getClassName(*slot));
        return;
    }
    id inst = nil;
    if (class_respondsToSelector(uiCls, sel_registerName("init"))) {
        inst = ((id (*)(id, SEL))objc_msgSend)(
            ((id (*)(id, SEL))objc_msgSend)((id)uiCls, sel_registerName("alloc")),
            sel_registerName("init"));
    }
    if (!inst) {
        inst = class_createInstance(uiCls, 0);
    }
    if (inst) {
        *slot = inst;
        __atomic_store_n(pred, -1, __ATOMIC_RELEASE);
        snprintf(pb26_seed_status, sizeof(pb26_seed_status), "seeded:%s", object_getClassName(inst));
    } else {
        snprintf(pb26_seed_status, sizeof(pb26_seed_status), "alloc-nil");
    }
}

static const char *const pb26_safe_gallery_exts[] = {
    "com.apple.GradientPoster.GradientPosterExtension",
    "com.apple.MercuryPoster",
    "com.apple.PhotosUIPrivate.PhotosPosterProvider",
    "com.apple.EmojiPoster.EmojiPosterExtension",
    "com.apple.Posters.KaleidoscopePosterApp.KaleidoscopePoster",
    "com.apple.PridePoster.PridePosterExtension",
};

static BOOL
pb26_is_safe_gallery_ext(const char *idstr)
{
    if (!idstr || !idstr[0]) return NO;
    for (size_t i = 0; i < sizeof(pb26_safe_gallery_exts) / sizeof(pb26_safe_gallery_exts[0]); i++) {
        if (strcmp(idstr, pb26_safe_gallery_exts[i]) == 0) return YES;
    }
    return NO;
}

static id
pb26_filter_gallery_descs(id desc_dict)
{
    if (!desc_dict || !pb26_responds(desc_dict, "allKeys")) return desc_dict;
    Class mdictCls = objc_getClass("NSMutableDictionary");
    if (!mdictCls) return desc_dict;
    id keys = ((id (*)(id, SEL))objc_msgSend)(desc_dict, sel_registerName("allKeys"));
    unsigned long n = keys && pb26_responds(keys, "count") ?
        ((unsigned long (*)(id, SEL))objc_msgSend)(keys, sel_registerName("count")) : 0;
    id out = ((id (*)(id, SEL, unsigned long))objc_msgSend)(
        (id)mdictCls, sel_registerName("dictionaryWithCapacity:"), n < 8UL ? n : 8UL);
    if (!out) return desc_dict;
    unsigned long kept = 0;
    for (unsigned long i = 0; i < n; i++) {
        id key = ((id (*)(id, SEL, unsigned long))objc_msgSend)(keys, sel_registerName("objectAtIndex:"), i);
        const char *kstr = text_of(key);
        if (!pb26_is_safe_gallery_ext(kstr)) continue;
        id val = ((id (*)(id, SEL, id))objc_msgSend)(desc_dict, sel_registerName("objectForKey:"), key);
        if (!val) continue;
        if (pb26_responds(val, "count") && pb26_responds(val, "subarrayWithRange:")) {
            unsigned long cnt = ((unsigned long (*)(id, SEL))objc_msgSend)(val, sel_registerName("count"));
            if (cnt == 0) continue;
            if (cnt > 4UL) {
                typedef struct { unsigned long loc, len; } pb26_range_t;
                pb26_range_t r = { 0UL, 4UL };
                id sub = ((id (*)(id, SEL, pb26_range_t))objc_msgSend)(
                    val, sel_registerName("subarrayWithRange:"), r);
                if (sub) val = sub;
            }
        }
        ((void (*)(id, SEL, id, id))objc_msgSend)(out, sel_registerName("setObject:forKey:"), val, key);
        kept++;
    }
    static unsigned logged;
    if (n > 0 && __atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4) {
        fprintf(stderr, "pb26 recovery: gallery whitelist %lu -> %lu safe exts\n", n, kept);
    }
    return out;
}

static id (*pb26_orig_gallery_init)(id, SEL, id, id, id);
static void (*pb26_orig_basic_handle)(id, SEL, id, id);
static void (*pb26_orig_basic_set)(id, SEL, id);
static id (*pb26_orig_initial_posters)(id, SEL, id, id);
static id (*pb26_orig_switcher_cfg)(id, SEL);
static int pb26_persisted_7565_checked;
static int pb26_basic_hooked;

static void
pb26_hook_basic_handle(id self, SEL selector, id desc_dict, id completion)
{
    pb26_orig_basic_handle(self, selector, pb26_filter_gallery_descs(desc_dict), completion);
}

static void
pb26_hook_basic_set(id self, SEL selector, id desc_dict)
{
    pb26_orig_basic_set(self, selector, pb26_filter_gallery_descs(desc_dict));
}

static void
pb26_install_basic_layout_hooks(void)
{
    if (__atomic_load_n(&pb26_basic_hooked, __ATOMIC_ACQUIRE)) return;
    Class bl = objc_getClass("PBFBasicPosterGalleryLayoutProvider");
    if (!bl) return;
    static const char *const handle_sels[] = {
        "handlePosterDescriptorsDidChange:withCompletion:",
        "handlePosterDescriptors:withCompletion:",
    };
    static const char *const set_sels[] = {
        "setPosterDescriptorsByExtensionBundleIdentifier:",
        "setPosterDescriptors:",
    };
    Method m;
    int hooked = 0;
    for (size_t i = 0; i < sizeof(handle_sels) / sizeof(handle_sels[0]); i++) {
        if ((m = class_getInstanceMethod(bl, sel_registerName(handle_sels[i])))) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)pb26_hook_basic_handle) {
                pb26_orig_basic_handle = (void (*)(id, SEL, id, id))method_setImplementation(m, (IMP)pb26_hook_basic_handle);
            }
            hooked++;
            break;
        }
    }
    for (size_t i = 0; i < sizeof(set_sels) / sizeof(set_sels[0]); i++) {
        if ((m = class_getInstanceMethod(bl, sel_registerName(set_sels[i])))) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)pb26_hook_basic_set) {
                pb26_orig_basic_set = (void (*)(id, SEL, id))method_setImplementation(m, (IMP)pb26_hook_basic_set);
            }
            hooked++;
            break;
        }
    }
    if (hooked > 0) {
        __atomic_store_n(&pb26_basic_hooked, 1, __ATOMIC_RELEASE);
        fprintf(stderr, "pb26 recovery: PBFBasicPosterGalleryLayoutProvider whitelist hooked (%d)\n", hooked);
    }
}

static id
pb26_lookup_template_path(id coord_provider, CFStringRef provider_id, CFStringRef desc_id)
{
    if (!coord_provider || !provider_id || !desc_id) return nil;
    if (!pb26_responds(coord_provider, "pbf_posterExtensionStoreCoordinatorForProviderIdentifier:error:")) return nil;
    id err = nil;
    id ext_coord = ((id (*)(id, SEL, id, id *))objc_msgSend)(
        coord_provider, sel_registerName("pbf_posterExtensionStoreCoordinatorForProviderIdentifier:error:"),
        (id)provider_id, &err);
    if (!ext_coord) return nil;
    if (pb26_responds(ext_coord, "staticDescriptorStoreCoordinatorForIdentifier:")) {
        id desc_coord = ((id (*)(id, SEL, id))objc_msgSend)(
            ext_coord, sel_registerName("staticDescriptorStoreCoordinatorForIdentifier:"), (id)desc_id);
        if (desc_coord && pb26_responds(desc_coord, "hasKnownVersions") &&
            ((BOOL (*)(id, SEL))objc_msgSend)(desc_coord, sel_registerName("hasKnownVersions")) &&
            pb26_responds(desc_coord, "pathOfLatestVersion")) {
            id p = ((id (*)(id, SEL))objc_msgSend)(desc_coord, sel_registerName("pathOfLatestVersion"));
            if (p) return p;
        }
    }
    if (pb26_responds(ext_coord, "dynamicDescriptorStoreCoordinatorForIdentifier:")) {
        id desc_coord = ((id (*)(id, SEL, id))objc_msgSend)(
            ext_coord, sel_registerName("dynamicDescriptorStoreCoordinatorForIdentifier:"), (id)desc_id);
        if (desc_coord && pb26_responds(desc_coord, "hasKnownVersions") &&
            ((BOOL (*)(id, SEL))objc_msgSend)(desc_coord, sel_registerName("hasKnownVersions")) &&
            pb26_responds(desc_coord, "pathOfLatestVersion")) {
            return ((id (*)(id, SEL))objc_msgSend)(desc_coord, sel_registerName("pathOfLatestVersion"));
        }
    }
    return nil;
}

static id
pb26_hook_initial_posters(id self, SEL selector, id coord_provider, id role)
{
    if (role && strcmp(text_of(role), "PRPosterRoleLockScreen") == 0) {
        static const char *const k_providers[2] = {
            "com.apple.GradientPoster.GradientPosterExtension",
            "com.apple.MercuryPoster",
        };
        static const char *const k_descs[2] = { "hero", "fluidity.one" };
        for (int i = 0; i < 2; i++) {
            CFStringRef pid_cf = CFStringCreateWithCString(kCFAllocatorDefault, k_providers[i], kCFStringEncodingUTF8);
            CFStringRef did_cf = CFStringCreateWithCString(kCFAllocatorDefault, k_descs[i], kCFStringEncodingUTF8);
            id tpath = (pid_cf && did_cf) ? pb26_lookup_template_path(coord_provider, pid_cf, did_cf) : nil;
            if (pid_cf) CFRelease(pid_cf);
            if (did_cf) CFRelease(did_cf);
            if (tpath && pb26_responds(self, "incomingPosterConfigurationForRole:templatePath:userInfo:")) {
                Class dictCls = objc_getClass("NSDictionary");
                Class arrCls = objc_getClass("NSArray");
                id uinfo = dictCls ? ((id (*)(id, SEL))objc_msgSend)((id)dictCls, sel_registerName("dictionary")) : nil;
                id cfg = ((id (*)(id, SEL, id, id, id))objc_msgSend)(
                    self, sel_registerName("incomingPosterConfigurationForRole:templatePath:userInfo:"),
                    role, tpath, uinfo);
                if (cfg && arrCls) {
                    id arr = ((id (*)(id, SEL, id))objc_msgSend)((id)arrCls, sel_registerName("arrayWithObject:"), cfg);
                    if (arr) {
                        fprintf(stderr, "pb26 recovery: initial LockScreen -> %s:%s\n", k_providers[i], k_descs[i]);
                        return arr;
                    }
                }
            }
        }
    }
    return pb26_orig_initial_posters ? pb26_orig_initial_posters(self, selector, coord_provider, role) : nil;
}

static id
pb26_hook_gallery_init(id self, SEL selector, id cacheURL, id layoutProvider, id assertionProvider)
{
    pb26_install_basic_layout_hooks();
    Class basicCls = objc_getClass("PBFBasicPosterGalleryLayoutProvider");
    if (basicCls) {
        id basic = ((id (*)(id, SEL))objc_msgSend)(
            ((id (*)(id, SEL))objc_msgSend)((id)basicCls, sel_registerName("alloc")),
            sel_registerName("init"));
        if (basic) {
            id res = pb26_orig_gallery_init(self, selector, cacheURL, basic, assertionProvider);
            ((void (*)(id, SEL))objc_msgSend)(basic, sel_registerName("release"));
            fprintf(stderr, "pb26 recovery: PBFGalleryController using offline PBFBasicPosterGalleryLayoutProvider\n");
            return res;
        }
    }
    return pb26_orig_gallery_init(self, selector, cacheURL, layoutProvider, assertionProvider);
}

static id
pb26_hook_switcher_cfg(id self, SEL selector)
{
    id sw = pb26_orig_switcher_cfg(self, selector);
    if (sw && !__atomic_load_n(&pb26_persisted_7565_checked, __ATOMIC_ACQUIRE) &&
        pb26_responds(sw, "configurations")) {
        id cfgs = ((id (*)(id, SEL))objc_msgSend)(sw, sel_registerName("configurations"));
        unsigned long cnt = cfgs && pb26_responds(cfgs, "count") ?
            ((unsigned long (*)(id, SEL))objc_msgSend)(cfgs, sel_registerName("count")) : 0;
        if (cnt != 1) {
            __atomic_store_n(&pb26_persisted_7565_checked, 1, __ATOMIC_RELEASE);
        } else {
            id active = ((id (*)(id, SEL, unsigned long))objc_msgSend)(cfgs, sel_registerName("objectAtIndex:"), 0UL);
            id prov = active && pb26_responds(active, "providerBundleIdentifier") ?
                ((id (*)(id, SEL))objc_msgSend)(active, sel_registerName("providerBundleIdentifier")) : nil;
            id desc = active && pb26_responds(active, "descriptorIdentifier") ?
                ((id (*)(id, SEL))objc_msgSend)(active, sel_registerName("descriptorIdentifier")) : nil;
            if (prov && strcmp(text_of(prov), "com.apple.WallpaperKit.CollectionsPoster") == 0 &&
                (!desc || strcmp(text_of(desc), "7565") == 0) &&
                __sync_bool_compare_and_swap(&pb26_persisted_7565_checked, 0, 1)) {
                id dsRef = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("retain"));
                if (dsRef && pb26_responds(dsRef, "resetRole:error:")) {
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC),
                        dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_LOW, 0), ^{
                            id err = nil;
                            BOOL ok = ((BOOL (*)(id, SEL, id, id *))objc_msgSend)(
                                dsRef, sel_registerName("resetRole:error:"),
                                (id)CFSTR("PRPosterRoleLockScreen"), &err);
                            fprintf(stderr, "pb26 recovery: resetRole PRPosterRoleLockScreen from 7565 ok=%d err=%.120s\n",
                                ok ? 1 : 0, text_of(err));
                            ((void (*)(id, SEL))objc_msgSend)(dsRef, sel_registerName("release"));
                        });
                }
            }
        }
    }
    return sw;
}

static void
pb26_install_gallery_and_default_hooks(void)
{
    Method m;
    Class gc = objc_getClass("PBFGalleryController");
    if (gc && (m = class_getInstanceMethod(gc, sel_registerName("initWithGalleryCacheURL:galleryLayoutProvider:runtimeAssertionProvider:"))))
        pb26_orig_gallery_init = (id (*)(id, SEL, id, id, id))method_setImplementation(m, (IMP)pb26_hook_gallery_init);
    pb26_install_basic_layout_hooks();
    Class ip = objc_getClass("PBFInitialPosterHelper");
    if (ip && (m = class_getClassMethod(ip, sel_registerName("initialPosterConfigurationsWithModelCoordinatorProvider:role:"))))
        pb26_orig_initial_posters = (id (*)(id, SEL, id, id))method_setImplementation(m, (IMP)pb26_hook_initial_posters);
    Class ds = objc_getClass("PBFPosterExtensionDataStore");
    if (ds && (m = class_getInstanceMethod(ds, sel_registerName("switcherConfiguration"))))
        pb26_orig_switcher_cfg = (id (*)(id, SEL))method_setImplementation(m, (IMP)pb26_hook_switcher_cfg);
    fprintf(stderr, "pb26 recovery: gallery/default hooks installed (gc=%d bl=%d ip=%d ds=%d)\n",
        pb26_orig_gallery_init != NULL, pb26_basic_hooked,
        pb26_orig_initial_posters != NULL, pb26_orig_switcher_cfg != NULL);
}

__attribute__((constructor)) static void
install_posterboard(void)
{
    const char *program = getprogname();
    if (!program) return;
    if (strcmp(program, "PosterBoard") != 0 && strstr(program, "Poster") != NULL) {
        const char *cur = getenv("EXTENSION_KIT_EXTENSION_TYPE");
        if (cur) snprintf(pb26_initial_ext_type, sizeof(pb26_initial_ext_type), "%s", cur);
        else snprintf(pb26_initial_ext_type, sizeof(pb26_initial_ext_type), "(null)");
        int argc = *_NSGetArgc();
        char **argv = *_NSGetArgv();
        if (argc >= 3 && argv[1] && argv[2] && strcmp(argv[1], "-LaunchArguments") == 0) {
            char *nb64 = pb26_rewrite_b64_type8_c(argv[2]);
            if (nb64) argv[2] = nb64;
        }
        pb26_seed_ui_running_extension();
    }
    if (sb26_boot_arg_present("songyuan_poster_prewarm=1")) {
        if (!strcmp(program, "SpringBoard") && pb26_recovery_enabled()) {
            dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 18 * NSEC_PER_SEC),
                dispatch_get_main_queue(), NULL, pb26_prewarm);
        }
        if (strcmp(program, "PosterBoard")) return;
        if (pb26_recovery_enabled()) {
            pb26_schedule_retry(0);
        }
    }
    if (!strcmp(program, "runningboardd")) {
        if (pb26_recovery_enabled()) {
            pb26_install_query_fallback();
            pb26_install_rb_hooks();
        }
        return;
    }
    if (!strcmp(program, "extensionkitservice")) {
        if (pb26_recovery_enabled()) {
            pb26_install_query_fallback();
        }
        return;
    }
    if (!strcmp(program, "SpringBoard")) {
        if (pb26_recovery_enabled()) {
            pb26_install_query_fallback();
            dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 18 * NSEC_PER_SEC),
                dispatch_get_main_queue(), NULL, pb26_prewarm);
        }
        return;
    }
    if (strcmp(program, "PosterBoard")) {
        if (strstr(program, "Poster") != NULL) {
            setenv("EXTENSION_KIT_EXTENSION_TYPE", "8", 1);
        }
        return;
    }
    if (pb26_recovery_enabled() && !sb26_boot_arg_present("songyuan_poster_prewarm=1")) {
        pb26_install_query_fallback();
        pb26_install_gallery_and_default_hooks();
        pb26_schedule_retry(0);
        fprintf(stderr, "pb26 recovery: bounded native provider and empty lock role recovery enabled for 23G90\n");
        Class epCls = objc_getClass("LSExtensionPointRecord");
        id err = nil;
        id ep = epCls ? ((id (*)(id, SEL, id, unsigned int, id *))objc_msgSend)(
            ((id (*)(id, SEL))objc_msgSend)((id)epCls, sel_registerName("alloc")),
            sel_registerName("initWithIdentifier:platform:error:"),
            (id)CFSTR("com.apple.posterkit.provider"), 2u, &err) : nil;
        id sdk = ep ? ((id (*)(id, SEL))objc_msgSend)(ep, sel_registerName("SDKDictionary")) : nil;
        id raw = sdk && pb26_responds(sdk, "_expensiveDictionaryRepresentation") ?
            ((id (*)(id, SEL))objc_msgSend)(sdk, sel_registerName("_expensiveDictionaryRepresentation")) : sdk;
        id exCfg = raw && pb26_responds(raw, "objectForKey:") ?
            ((id (*)(id, SEL, id))objc_msgSend)(raw, sel_registerName("objectForKey:"), (id)CFSTR("EXExtensionPointConfiguration")) : nil;
        fprintf(stderr, "pb26 recovery: posterkit EXExtensionPointConfiguration=%.240s\n", text_of(exCfg));
        if (ep) ((void (*)(id, SEL))objc_msgSend)(ep, sel_registerName("release"));
    }
    replace("NSError", "initWithDomain:code:userInfo:", (IMP)logged_error_init, &error_init);
    replace("PBFPosterExtensionDataStore",
        "initWithURL:runtimeAssertionProvider:extensionProvider:observer:wasMigrationJustPerformed:"
        "applicationStateMonitor:error:", (IMP)logged_store_init, &store_init);
    replace("PBFPosterExtensionDataStoreMigrator", "isDataStoreUpToDateForCurrentVersion",
        (IMP)logged_up_to_date, &up_to_date);
    replace("PBFPosterExtensionDataStoreMigrator", "migrateDataStoreToCurrentVersion:",
        (IMP)logged_migrate, &migrate);
    replace("PBFPosterExtensionDataStoreMigrator", "performPosterBundleIdentifierMigrationIfNeeded:",
        (IMP)logged_bundle_migration, &bundle_migration);
    replace("PBFPosterExtensionDataStoreMigrator", "validateDataStoreIntegrity:", (IMP)logged_validate,
        &validate);
    replace("PBFPosterExtensionDataStoreSQLiteDatabase", "initWithURL:options:error:",
        (IMP)logged_database_init, &database_init);
    replace("PBFPosterExtensionDataStoreXPCServiceGlue",
        "_lock_performNecessaryMigrationsForDataStoreAtURL:shouldForce:error:",
        (IMP)logged_necessary_migrations, &necessary_migrations);
    replace_in(YES, "PBFPosterExtensionDataStoreMigrator",
        "migrateDataStoreAtBaseURL:fromVersion:toVersion:cleanupAfterMigrationSucceeds:error:",
        (IMP)logged_migrate_between, &migrate_between);
    replace("PBFPosterExtensionDataStoreMigrator", "_mostUpToDateValidDataStoreToMigrateFrom",
        (IMP)logged_newest_valid, &newest_valid);
    replace("NSURL", "pbf_URLIsReachableAndConformToResourceValues:error:", (IMP)logged_reachable_conform,
        &reachable_conform);
    replace("NSURL", "pbf_URLConformsToExpectedResourceValues:error:", (IMP)logged_conforms, &conforms);
    replace("NSURL", "pbf_updateResourceValues:error:", (IMP)logged_update_values, &update_values);
    replace("NSURL", "pbf_recursivelyUpdateResourceValues:error:", (IMP)logged_recursive_update,
        &recursive_update);
    fprintf(stderr, "pb26: watching NSError, the data store init and its steps\n");
}

/*
 * MercuryPosterExtension, the provider of the default wallpaper, is an ExtensionKit extension
 * whose standard error is /dev/null, so its os_log lines and the Metal library's printf output are
 * lost. Here its standard error goes into a pipe and a thread passes each line to
 * kern.annibale.say ("say PID MercuryPosterExtension: ...").
 *
 * It has no launchd job for JOB_ENV to give variables to: /annibale/etc/env/MercuryPosterExtension
 * (EXT_ENV in tools/k90auto/package.py), one KEY=VALUE a line, is put in its environment here and
 * the process executes itself again, because some variables are read once while libSystem starts,
 * before any inserted library runs: OS_ACTIVITY_DT_MODE=YES, the copy of os_log on standard error,
 * set here and not again in kernel-12377-cmd44-bo25 printed none of the extension's os_log lines.
 * ANNIBALE_EXT_ENV marks the second start. The kernel inserts this library again at that exec
 * (kern.exec_inject matches the program name).
 */
#define EXT_ENV_FILE "/annibale/etc/env/MercuryPosterExtension"

static int
read_env(const char *path)
{
    FILE *file = fopen(path, "r");
    char line[256];
    int count = 0;

    while (file != NULL && fgets(line, sizeof(line), file) != NULL) {
        char *equals = strchr(line, '=');

        line[strcspn(line, "\n")] = '\0';
        if (equals == NULL || equals == line) continue;
        *equals = '\0';
        setenv(line, equals + 1, 1);
        count++;
    }
    if (file != NULL) fclose(file);
    return count;
}

static void *
forward_stderr(void *arg)
{
    FILE *in = fdopen((int)(intptr_t)arg, "r");
    char line[256];

    /* paced under the 200 lines a second the kernel keeps; a full pipe makes the writer wait */
    while (in != NULL && fgets(line, sizeof(line), in) != NULL) {
        sysctlbyname("kern.annibale.say", NULL, NULL, line, strlen(line));
        usleep(5000);
    }
    return NULL;
}

static int s_wallpaper_suspended = 0;
#define MAX_DISPLAY_LINKS 16
static id s_display_links[MAX_DISPLAY_LINKS];
static int s_num_display_links = 0;
static pthread_mutex_t s_link_mutex = PTHREAD_MUTEX_INITIALIZER;

static void (*orig_add_to_run_loop)(id, SEL, id, id);
static void (*orig_display_link_invalidate)(id, SEL);

static void
mercury_display_link_add_to_run_loop(id self, SEL cmd, id runloop, id mode)
{
    pthread_mutex_lock(&s_link_mutex);
    int found = 0;
    for (int i = 0; i < s_num_display_links; i++) {
        if (s_display_links[i] == self) {
            found = 1;
            break;
        }
    }
    if (!found && s_num_display_links < MAX_DISPLAY_LINKS) {
        s_display_links[s_num_display_links++] = self;
    }
    if (s_wallpaper_suspended) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(self, sel_registerName("setPaused:"), YES);
    }
    pthread_mutex_unlock(&s_link_mutex);

    if (orig_add_to_run_loop) {
        orig_add_to_run_loop(self, cmd, runloop, mode);
    }
}

static void
mercury_display_link_invalidate(id self, SEL cmd)
{
    pthread_mutex_lock(&s_link_mutex);
    for (int i = 0; i < s_num_display_links; i++) {
        if (s_display_links[i] == self) {
            s_display_links[i] = s_display_links[--s_num_display_links];
            break;
        }
    }
    pthread_mutex_unlock(&s_link_mutex);

    if (orig_display_link_invalidate) {
        orig_display_link_invalidate(self, cmd);
    }
}

static void
mercury_set_suspended(int suspend)
{
    pthread_mutex_lock(&s_link_mutex);
    if (s_wallpaper_suspended == suspend) {
        pthread_mutex_unlock(&s_link_mutex);
        return;
    }
    s_wallpaper_suspended = suspend;
    for (int i = 0; i < s_num_display_links; i++) {
        id link = s_display_links[i];
        if (link) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(link, sel_registerName("setPaused:"), suspend ? YES : NO);
        }
    }
    pthread_mutex_unlock(&s_link_mutex);
    fprintf(stderr, "pb26: mercury poster submissions %s\n", suspend ? "suspended" : "resumed");
}

enum {
    PB_HOOK_DISPLAYLINK = 1u << 0,
    PB_HOOK_NOTIFY      = 1u << 1,
    PB_HOOK_ALL         = PB_HOOK_DISPLAYLINK | PB_HOOK_NOTIFY,
};
static unsigned s_mercury_hooks_mask = 0;

static void
install_mercury_hooks(void)
{
    unsigned before = s_mercury_hooks_mask;
    if ((before & PB_HOOK_ALL) == PB_HOOK_ALL) return;

    if (!(s_mercury_hooks_mask & PB_HOOK_DISPLAYLINK)) {
        Class dl_cls = objc_getClass("CADisplayLink");
        if (dl_cls) {
            Method m_add = class_getInstanceMethod(dl_cls, sel_registerName("addToRunLoop:forMode:"));
            if (m_add) {
                orig_add_to_run_loop = (void (*)(id, SEL, id, id))method_getImplementation(m_add);
                method_setImplementation(m_add, (IMP)mercury_display_link_add_to_run_loop);
            }
            Method m_inv = class_getInstanceMethod(dl_cls, sel_registerName("invalidate"));
            if (m_inv) {
                orig_display_link_invalidate = (void (*)(id, SEL))method_getImplementation(m_inv);
                method_setImplementation(m_inv, (IMP)mercury_display_link_invalidate);
            }
            s_mercury_hooks_mask |= PB_HOOK_DISPLAYLINK;
        }
    }


    if (!(s_mercury_hooks_mask & PB_HOOK_NOTIFY)) {
        int token_suspend = 0;
        if (notify_register_dispatch("com.annibale.wallpaper.suspend", &token_suspend,
            dispatch_get_main_queue(), ^(int t) {
            (void)t;
            mercury_set_suspended(1);
        }) == NOTIFY_STATUS_OK) {
            uint64_t initial = 0;
            if (notify_get_state(token_suspend, &initial) == NOTIFY_STATUS_OK && initial != 0) {
                mercury_set_suspended(1);
            }
        }

        int token_resume = 0;
        notify_register_dispatch("com.annibale.wallpaper.resume", &token_resume,
            dispatch_get_main_queue(), ^(int t) {
            (void)t;
            mercury_set_suspended(0);
        });
        s_mercury_hooks_mask |= PB_HOOK_NOTIFY;
    }

    if (s_mercury_hooks_mask != before && (s_mercury_hooks_mask & PB_HOOK_ALL) == PB_HOOK_ALL) {
        fprintf(stderr, "pb26: mercury poster throttling and suspension hooks installed\n");
    }
}

static void
mercury_image_callback(const struct mach_header *header, intptr_t slide)
{
    (void)header;
    (void)slide;
    if ((s_mercury_hooks_mask & PB_HOOK_ALL) != PB_HOOK_ALL) {
        install_mercury_hooks();
    }
}

static mach_port_t pb26_main_mach_thread;

static void
pb26_sample_main_stack(const char *tag)
{
    if (!pb26_main_mach_thread) return;
    arm_thread_state64_t state;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(pb26_main_mach_thread, ARM_THREAD_STATE64, (thread_state_t)&state, &count) != KERN_SUCCESS) {
        return;
    }
    uintptr_t pc = (uintptr_t)arm_thread_state64_get_pc(state);
    uintptr_t fp = (uintptr_t)arm_thread_state64_get_fp(state);
    char msg[512];
    int pos = snprintf(msg, sizeof(msg), "pb26 %s:", tag);
    for (int i = 0; i < 12 && pc && pos < (int)sizeof(msg) - 48; i++) {
        Dl_info info = {0};
        if (dladdr((const void *)pc, &info) && info.dli_fname) {
            const char *base = strrchr(info.dli_fname, '/');
            base = base ? base + 1 : info.dli_fname;
            uintptr_t off = pc - (uintptr_t)info.dli_fbase;
            if (info.dli_sname) {
                pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, " %s`%s(+%#lx)",
                    base, info.dli_sname, (unsigned long)(pc - (uintptr_t)info.dli_saddr));
            } else {
                pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, " %s+%#lx", base, (unsigned long)off);
            }
        } else {
            pos += snprintf(msg + pos, sizeof(msg) - (size_t)pos, " %#lx", (unsigned long)pc);
        }
        if (!fp || (fp & 7) || fp < 0x100000000ULL) break;
        uintptr_t next_fp = ((uintptr_t *)fp)[0] & 0x7fffffffffffULL;
        uintptr_t next_pc = ((uintptr_t *)fp)[1] & 0x7fffffffffffULL;
        if (next_fp <= fp) break;
        fp = next_fp;
        pc = next_pc;
    }
    if (pos < (int)sizeof(msg) - 2) {
        msg[pos++] = '\n';
        msg[pos] = '\0';
    }
    fprintf(stderr, "%s", msg);
}

static void *
pb26_mercury_sampler(void *arg)
{
    (void)arg;
    sleep(4);
    pb26_sample_main_stack("mercury-stack-4s");
    sleep(6);
    pb26_sample_main_stack("mercury-stack-10s");
    return NULL;
}

__attribute__((constructor)) static void
install_mercury(void)
{
    int ends[2];
    pthread_t thread;

    if (!getprogname() || strcmp(getprogname(), "MercuryPosterExtension")) return;
    pb26_main_mach_thread = mach_thread_self();
    if (getenv("ANNIBALE_EXT_ENV") == NULL && read_env(EXT_ENV_FILE) > 0) {
        char path[1024];
        uint32_t size = sizeof(path);

        setenv("ANNIBALE_EXT_ENV", EXT_ENV_FILE, 1);
        if (_NSGetExecutablePath(path, &size) == 0)
            execve(path, *_NSGetArgv(), *_NSGetEnviron());
    }

    install_mercury_hooks();
    _dyld_register_func_for_add_image(mercury_image_callback);

    if (pipe(ends) != 0) return;
    if (pthread_create(&thread, NULL, forward_stderr, (void *)(intptr_t)ends[0]) != 0) {
        close(ends[0]);
        close(ends[1]);
        return;
    }
    pthread_detach(thread);
    dup2(ends[1], STDERR_FILENO);
    close(ends[1]);
    if (getenv("ANNIBALE_EXT_ENV") != NULL)
        fprintf(stderr, "pb26: started again with the variables of %s\n", EXT_ENV_FILE);
    pthread_t sampler_tid;
    if (pthread_create(&sampler_tid, NULL, pb26_mercury_sampler, NULL) == 0) {
        pthread_detach(sampler_tid);
    }
}


/*
 * Poster snapshots as PNG. PosterUIFoundation writes every snapshot as ATX ("Snapshot-[%@].atx",
 * +[PUIImageOnDiskFormat defaultATX]): ASTC blocks laid out for Apple's GPU. SpringBoard's wallpaper
 * window shows such a snapshot, QuartzCore sends it to backboardd as a block-compressed image, and
 * here its data is empty: SpringBoard asks for a memory entry of 0 bytes (kernel-12377-cmd46-bo34),
 * backboardd answers "CompressedImage port is MACH_PORT_NULL!" and drops the whole commit of the
 * window, the hosted poster scene included. Both ATX formats answer with the PNG one instead; the
 * reader goes by the bytes and not by the file name. PosterUIFoundation is loaded at launch by
 * PosterBoard, SpringBoard and the poster extensions, and otherwise when an image is added.
 */
static id
png_format(id self, SEL cmd)
{
    (void)cmd;
    return ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("png"));
}

static id
png_format_sized(id self, SEL cmd, long block_size, BOOL twiddling)
{
    (void)block_size;
    (void)twiddling;
    return png_format(self, cmd);
}

static void
use_png_snapshots(const struct mach_header *header, intptr_t slide)
{
    static int done;
    Class format = objc_getClass("PUIImageOnDiskFormat");

    (void)header;
    (void)slide;
    if (done || !format) return;
    done = 1;
    method_setImplementation(class_getClassMethod(format, sel_registerName("defaultATX")),
        (IMP)png_format);
    method_setImplementation(class_getClassMethod(format, sel_registerName("atxWithBlockSize:twiddling:")),
        (IMP)png_format_sized);
    int argc = *_NSGetArgc();
    char **argv = *_NSGetArgv();
    const char *prog = getprogname();
    const char *mtl_status = "skip";
    char mtl_buf[96];
    if (prog && strcmp(prog, "PosterBoard") != 0 && strstr(prog, "Poster") != NULL) {
        CFPreferencesSetAppValue(CFSTR("CAEnableIOSurfaceCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
        void *mh = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY);
        id (*create_dev)(void) = mh ? (id (*)(void))dlsym(mh, "MTLCreateSystemDefaultDevice") : NULL;
        id dev = create_dev ? create_dev() : nil;
        if (dev) {
            id nm = pb26_responds(dev, "name") ? ((id (*)(id, SEL))objc_msgSend)(dev, sel_registerName("name")) : nil;
            snprintf(mtl_buf, sizeof(mtl_buf), "%s(%s)", object_getClassName(dev), text_of(nm));
            mtl_status = mtl_buf;
            ((void (*)(id, SEL))objc_msgSend)(dev, sel_registerName("release"));
        } else {
            mtl_status = create_dev ? "nil" : "no-sym";
        }
    }
    fprintf(stderr, "pb26: %s writes poster snapshots as PNG (seed=%s mtl=%s initExt=%s extType=%s argc=%d a1=%s a2=%s)\n",
        prog ? prog : "?", pb26_seed_status, mtl_status, pb26_initial_ext_type,
        getenv("EXTENSION_KIT_EXTENSION_TYPE") ? getenv("EXTENSION_KIT_EXTENSION_TYPE") : "(null)",
        argc, argc > 1 && argv[1] ? argv[1] : "-", argc > 2 && argv[2] ? argv[2] : "-");
}

__attribute__((constructor)) static void
install_png_snapshots(void)
{
    _dyld_register_func_for_add_image(use_png_snapshots);
}

static BOOL
pb26_is_poster_host_process(void)
{
    const char *program = getprogname();
    if (!program) return NO;
    return !strcmp(program, "PosterBoard") ||
        !strcmp(program, "SpringBoard") ||
        !strcmp(program, "runningboardd") ||
        !strcmp(program, "extensionkitservice");
}

static CFTypeRef
pb26_SecTaskCopyValueForEntitlement(void *task, CFStringRef entitlement, CFErrorRef *error)
{
    CFTypeRef value = SecTaskCopyValueForEntitlement(task, entitlement, error);
    if (!value && entitlement &&
        CFStringCompare(entitlement, CFSTR("com.apple.runningboard.extensionkit"), 0) == kCFCompareEqualTo &&
        pb26_is_poster_host_process() && pb26_recovery_enabled()) {
        if (error && *error) {
            CFRelease(*error);
            *error = NULL;
        }
        return kCFBooleanTrue;
    }
    if (!value && entitlement &&
        CFStringCompare(entitlement, CFSTR("com.apple.extensionkit.host.extension-point-identifiers"), 0) == kCFCompareEqualTo &&
        pb26_is_poster_host_process() && pb26_recovery_enabled()) {
        if (error && *error) {
            CFRelease(*error);
            *error = NULL;
        }
        CFStringRef item = CFSTR("com.apple.posterkit.provider");
        CFArrayRef arr = CFArrayCreate(kCFAllocatorDefault, (const void **)&item, 1, &kCFTypeArrayCallBacks);
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4) {
            fprintf(stderr, "pb26 recovery: supplied host extension-point-identifiers via SecTask in %s\n",
                getprogname() ? getprogname() : "?");
        }
        return arr;
    }
    return value;
}

static xpc_object_t
pb26_xpc_copy_entitlement_for_token(const char *name, const audit_token_t *token)
{
    xpc_object_t value = xpc_copy_entitlement_for_token(name, token);
    if (!value && name &&
        strcmp(name, "com.apple.runningboard.extensionkit") == 0 &&
        pb26_is_poster_host_process() && pb26_recovery_enabled()) {
        return xpc_bool_create(true);
    }
    if (!value && name &&
        strcmp(name, "com.apple.extensionkit.host.extension-point-identifiers") == 0 &&
        pb26_is_poster_host_process() && pb26_recovery_enabled()) {
        xpc_object_t arr = xpc_array_create(NULL, 0);
        if (arr) xpc_array_set_string(arr, XPC_ARRAY_APPEND, "com.apple.posterkit.provider");
        static unsigned logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4) {
            fprintf(stderr, "pb26 recovery: supplied host extension-point-identifiers via xpc in %s\n",
                getprogname() ? getprogname() : "?");
        }
        return arr;
    }
    return value;
}

__attribute__((used, section("__DATA,__interpose"))) static struct {
    const void *replacement;
    const void *replacee;
} pb26_entitlement_interpose[] = {
    { (const void *)pb26_SecTaskCopyValueForEntitlement, (const void *)SecTaskCopyValueForEntitlement },
    { (const void *)pb26_xpc_copy_entitlement_for_token, (const void *)xpc_copy_entitlement_for_token },
};
