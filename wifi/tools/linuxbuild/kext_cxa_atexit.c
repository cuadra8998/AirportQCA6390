/*
 * __cxa_atexit for kexts built with upstream clang (tools/linuxbuild).
 *
 * Upstream LLVM lowers the destructors of globals on Darwin (every IOKit
 * class's metaclass object) to a __cxa_atexit registration that runs from
 * __mod_init_func; no flag turns that off any more. The kernel does not export
 * __cxa_atexit, so the kext would carry an import nothing resolves, and
 * OpenCore refuses it ("Prelinked injection ... - Invalid Parameter").
 *
 * This private definition records the registrations and never runs them. The
 * only destructors registered this way are static objects' (OSMetaClass
 * instances), which matter only when a kext unloads; a kext OpenCore links
 * into the boot kernel collection cannot unload. The kernel runs the
 * registrations at kext start (OSRuntimeInitializeCPP -> __mod_init_func),
 * single-threaded, so no lock is needed.
 *
 * Hidden visibility: the symbol stays inside the kext and can never clash
 * with, or stand in for, a kernel symbol. cc-darwin adds the object to every
 * kext link.
 */
typedef void (*kext_dtor_fn)(void *);

#define KEXT_ATEXIT_MAX	256

static struct {
	kext_dtor_fn fn;
	void *arg;
} kext_atexit_list[KEXT_ATEXIT_MAX];
static unsigned int kext_atexit_count;

__attribute__((visibility("hidden"))) int
__cxa_atexit(kext_dtor_fn fn, void *arg, void *dso)
{
	(void)dso;
	if (kext_atexit_count < KEXT_ATEXIT_MAX) {
		kext_atexit_list[kext_atexit_count].fn = fn;
		kext_atexit_list[kext_atexit_count].arg = arg;
		kext_atexit_count++;
	}
	return 0;
}
