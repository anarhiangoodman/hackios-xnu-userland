/*
 * songyuan-ls-register: idempotent boot helper that ensures LaunchServices has
 * registered PosterKit.framework's com.apple.posterkit.provider extension point
 * and linked the stock wallpaper extensions.
 */
#import <Foundation/Foundation.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

static int
count_poster_extensions(Class epCls, Class aeCls)
{
    NSError *err = nil;
    id ep = ((id (*)(id, SEL, id, unsigned int, NSError **))objc_msgSend)(
        [epCls alloc], sel_registerName("initWithIdentifier:platform:error:"),
        @"com.apple.posterkit.provider", 2u, &err);
    if (!ep) return -1;
    id en = ((id (*)(id, SEL, id, unsigned long long))objc_msgSend)(
        aeCls, sel_registerName("enumeratorWithExtensionPointRecord:options:"), ep, 0ULL);
    int n = 0;
    for (id obj in en) {
        (void)obj;
        n++;
    }
    [ep release];
    return n;
}

int
main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
    Class wsCls = objc_getClass("LSApplicationWorkspace");
    Class epCls = objc_getClass("LSExtensionPointRecord");
    Class aeCls = objc_getClass("LSApplicationExtensionRecord");
    if (!wsCls || !epCls || !aeCls) {
        printf("songyuan-ls-register: CoreServices classes unavailable\n");
        [pool drain];
        return 1;
    }
    int linked = count_poster_extensions(epCls, aeCls);
    if (linked > 0) {
        printf("songyuan-ls-register: posterkit.provider already linked (%d extensions)\n", linked);
        [pool drain];
        return 0;
    }
    id ws = ((id (*)(id, SEL))objc_msgSend)(wsCls, sel_registerName("defaultWorkspace"));
    NSURL *pkUrl = [NSURL fileURLWithPath:@"/System/Library/PrivateFrameworks/PosterKit.framework"];
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    ((void (*)(id, SEL, id, id))objc_msgSend)(
        ws, sel_registerName("rebuildDatabaseContentForFrameworkAtURL:completionHandler:"),
        pkUrl, ^(BOOL ok, NSError *err) {
            printf("songyuan-ls-register: rebuildFramework(PosterKit) ok=%d err=%s\n",
                   ok, err ? [[err description] UTF8String] : "nil");
            dispatch_semaphore_signal(sem);
        });
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15LL * NSEC_PER_SEC));
    NSURL *mUrl = [NSURL fileURLWithPath:@"/System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex"];
    BOOL ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, sel_registerName("registerPlugin:"), mUrl);
    linked = count_poster_extensions(epCls, aeCls);
    printf("songyuan-ls-register: registerPlugin(MercuryPosterExtension) ok=%d linked=%d\n", ok, linked);
    [pool drain];
    return 0;
}
