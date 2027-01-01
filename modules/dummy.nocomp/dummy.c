#include <aurix/axapi.h>
#include <aurix/sys/aurix/mod.h>

static int dummy_init(void)
{
	mod_log("Hello, world!\n");
	return 0;
}

static struct axmod_info module_info
	__attribute__((section(".aurix.mod"), used)) = {
		.name = "dummy",
		.desc = "Minimal hello-world kernel module",
		.author = "Aurix",
		.mod_init = dummy_init,
		.mod_exit = NULL,
	};
