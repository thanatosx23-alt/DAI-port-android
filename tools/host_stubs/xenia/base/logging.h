// Host builds of runtime files (tools/*_host.cc): Xenia's logging macros as no-ops. The
// runtime's own files log through Xenia; a host test checks their results instead.
#pragma once
#define XELOGI(...) ((void)0)
#define XELOGW(...) ((void)0)
#define XELOGE(...) ((void)0)
