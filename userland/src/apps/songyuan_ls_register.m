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

static NSSet *
poster_identifiers(Class epCls, Class aeCls)
{
    NSError *err = nil;
    id ep = ((id (*)(id, SEL, id, unsigned int, NSError **))objc_msgSend)(
        [epCls alloc], sel_registerName("initWithIdentifier:platform:error:"),
        @"com.apple.posterkit.provider", 2u, &err);
    if (!ep) return nil;
    id en = ((id (*)(id, SEL, id, unsigned long long))objc_msgSend)(
        aeCls, sel_registerName("enumeratorWithExtensionPointRecord:options:"), ep, 0ULL);
    NSMutableSet *ids = en ? [NSMutableSet set] : nil;
    for (id record in en) {
        NSString *bid = ((id (*)(id, SEL))objc_msgSend)(record, sel_registerName("bundleIdentifier"));
        if (bid.length) [ids addObject:bid];
    }
    [ep release];
    return ids;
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
    NSDictionary *providers = @{
        @"com.apple.MercuryPoster": @"/System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex",
        @"com.apple.GradientPoster.GradientPosterExtension": @"/Applications/GradientPoster.app/Extensions/GradientPosterExtension.appex"
    };
    NSSet *linked = poster_identifiers(epCls, aeCls);
    id ws = ((id (*)(id, SEL))objc_msgSend)(wsCls, sel_registerName("defaultWorkspace"));
    if (!linked.count && ws) {
        NSURL *pkUrl = [NSURL fileURLWithPath:@"/System/Library/PrivateFrameworks/PosterKit.framework"];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        ((void (*)(id, SEL, id, id))objc_msgSend)(
            ws, sel_registerName("rebuildDatabaseContentForFrameworkAtURL:completionHandler:"),
            pkUrl, ^(BOOL ok, NSError *err) {
                printf("songyuan-ls-register: rebuildFramework(PosterKit) ok=%d err=%s\n",
                       ok, err ? [[err description] UTF8String] : "nil");
                dispatch_semaphore_signal(sem);
            });
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15LL * NSEC_PER_SEC))) {
            puts("songyuan-ls-register: PosterKit rebuild timed out");
            [pool drain];
            return 1;
        }
        linked = poster_identifiers(epCls, aeCls);
    }
    for (NSString *bid in providers) {
        if ([linked containsObject:bid]) continue;
        NSURL *url = [NSURL fileURLWithPath:providers[bid]];
        if (![[[NSBundle bundleWithURL:url] bundleIdentifier] isEqualToString:bid]) {
            printf("songyuan-ls-register: missing or mismatched %s\n", bid.UTF8String);
            continue;
        }
        BOOL ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, sel_registerName("registerPlugin:"), url);
        printf("songyuan-ls-register: register %s ok=%d\n", bid.UTF8String, ok);
        linked = poster_identifiers(epCls, aeCls);
    }
    BOOL complete = YES;
    for (NSString *bid in providers) {
        BOOL found = [linked containsObject:bid];
        printf("songyuan-ls-register: %s linked=%d\n", bid.UTF8String, found);
        if (!found) complete = NO;
    }
    [pool drain];
    return complete ? 0 : 1;
}
