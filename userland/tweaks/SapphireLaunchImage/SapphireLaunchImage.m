/*
 * SapphireLaunchImage (SpringBoard): launch images for every app again (0.1.9).
 *
 * On this port an app's first launch (and every launch after) zoomed into black: SpringBoard denylisted almost every
 * app's launch image on its first launch. For apps whose launch screen is a storyboard/xib and that are not deletable
 * system apps, SplashBoard checks the storyboard's code signature in SpringBoard first
 * (SecStaticCodeValidateResourceWithErrors on LaunchScreen.storyboardc/...); on our re-signed root filesystem it fails
 * (-67030), XBLaunchStoryboardErrorDomain code 11, and -[XBLaunchImageProvider _addBadLaunchInterfaceToDenyList:
 * forError:] marks the app "has a bad launch image until it is updated" at once. Deletable apps (Tips) skip the check,
 * and their images are generated fine under Metal (0.12 s). (testers/agent-reports/launch-black.md)
 *
 * 1. SecStaticCodeValidateResourceWithErrors: the original first; if it fails for a launch-screen resource inside an
 *    .app (.storyboardc / .nib), success. Every other use keeps the real answer.
 * 2. _addBadLaunchInterfaceToDenyList:forError: ignores codes 8 (timeout), 9 (XPC) and 11 (signature).
 * 3. 10 s after SpringBoard starts: apps already denylisted are taken off the list the way iOS does it on an app
 *    update (-[XBApplicationDataStore _removeBundleIdentifierFromLaunchInterfaceDenyList:]).
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <Security/Security.h>

#define TAG "SapphireLaunchImage: "

typedef OSStatus (*validate_t)(void *code, CFURLRef path, uint32_t flags, CFErrorRef *errors);
static validate_t orig_validate;
static unsigned forgiven;

static OSStatus
my_validate(void *code, CFURLRef path, uint32_t flags, CFErrorRef *errors)
{
	OSStatus s = orig_validate(code, path, flags, errors);
	if (s != errSecSuccess && path != NULL) {
		char p[1024];
		if (CFURLGetFileSystemRepresentation(path, true, (UInt8 *)p, sizeof p) && strstr(p, ".app/") != NULL &&
		    (strstr(p, ".storyboardc") != NULL || strstr(p, ".nib") != NULL)) {
			if (errors != NULL && *errors != NULL) {
				CFRelease(*errors);
				*errors = NULL;
			}
			if (forgiven++ < 20) {
				NSLog(@TAG "launch screen %s: signature check %d forgiven", p, (int)s);
			}
			return errSecSuccess;
		}
	}
	return s;
}

static void (*orig_deny)(id, SEL, id, NSError *);

static void
my_deny(id self, SEL sel, id iface, NSError *error)
{
	NSInteger c = [error isKindOfClass:[NSError class]] ? error.code : -1;
	if (c == 8 || c == 9 || c == 11) {
		NSLog(@TAG "not denylisting a launch interface for error %ld (%@)", (long)c, error.domain);
		return;
	}
	orig_deny(self, sel, iface, error);
}

static void
clear_denylist(void)
{
	Class storeClass = objc_getClass("XBApplicationDataStore");
	Class wsClass = objc_getClass("LSApplicationWorkspace");
	SEL shared = sel_registerName("sharedInstance"), load = sel_registerName("_loadCompatibilityInfoForBundleIdentifier:");
	SEL remove = sel_registerName("_removeBundleIdentifierFromLaunchInterfaceDenyList:");
	SEL bad = sel_registerName("hasKnownBadLaunchImage");
	if (storeClass == Nil || wsClass == Nil || ![storeClass respondsToSelector:shared]) {
		NSLog(@TAG "no XBApplicationDataStore / LSApplicationWorkspace: denylist left alone");
		return;
	}
	id store = ((id (*)(id, SEL))objc_msgSend)(storeClass, shared);
	id ws = ((id (*)(id, SEL))objc_msgSend)(wsClass, sel_registerName("defaultWorkspace"));
	if (store == nil || ![store respondsToSelector:remove] || ![store respondsToSelector:load]) {
		NSLog(@TAG "XBApplicationDataStore without the expected methods: denylist left alone");
		return;
	}
	NSArray *apps = ((id (*)(id, SEL))objc_msgSend)(ws, sel_registerName("allInstalledApplications"));
	unsigned cleared = 0;
	for (id app in apps) {
		NSString *bid = [app respondsToSelector:sel_registerName("applicationIdentifier")] ?
		    ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("applicationIdentifier")) : nil;
		if (![bid isKindOfClass:[NSString class]]) {
			continue;
		}
		id info = ((id (*)(id, SEL, id))objc_msgSend)(store, load, bid);
		if (info != nil && [info respondsToSelector:bad] && ((BOOL (*)(id, SEL))objc_msgSend)(info, bad)) {
			((void (*)(id, SEL, id))objc_msgSend)(store, remove, bid);
			NSLog(@TAG "%@ taken off the launch image denylist", bid);
			cleared++;
		}
	}
	NSLog(@TAG "denylist: %u apps cleared (of %lu)", cleared, (unsigned long)apps.count);
}

__attribute__((constructor)) static void
init(void)
{
	if (![[[NSProcessInfo processInfo] processName] isEqualToString:@"SpringBoard"]) {
		return;
	}
	typedef void (*hookf_t)(void *, void *, void **);
	hookf_t hook = (hookf_t)dlsym(RTLD_DEFAULT, "MSHookFunction");
	if (hook == NULL) {
		void *h = dlopen("/var/jb/usr/lib/libellekit.dylib", RTLD_NOW);
		if (h == NULL) {
			h = dlopen("/var/jb/usr/lib/libsubstrate.dylib", RTLD_NOW);
		}
		if (h != NULL) {
			hook = (hookf_t)dlsym(h, "MSHookFunction");
		}
	}
	void *target = dlsym(RTLD_DEFAULT, "SecStaticCodeValidateResourceWithErrors");
	if (hook != NULL && target != NULL) {
		hook(target, (void *)my_validate, (void **)&orig_validate);
		NSLog(@TAG "SecStaticCodeValidateResourceWithErrors hooked");
	} else {
		NSLog(@TAG "not hooked: MSHookFunction %p, SecStaticCodeValidateResourceWithErrors %p", hook, target);
	}
	Class prov = objc_getClass("XBLaunchImageProvider");
	Method m = prov ? class_getInstanceMethod(prov, sel_registerName("_addBadLaunchInterfaceToDenyList:forError:")) : NULL;
	if (m != NULL) {
		orig_deny = (void (*)(id, SEL, id, NSError *))method_setImplementation(m, (IMP)my_deny);
	} else {
		NSLog(@TAG "no -[XBLaunchImageProvider _addBadLaunchInterfaceToDenyList:forError:]");
	}
	if (orig_validate != NULL) {        /* clearing without the validation hook would only deny them again */
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
			clear_denylist();
		});
	}
}
