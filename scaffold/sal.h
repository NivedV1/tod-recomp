#pragma once

// Minimal Source Annotation Language macros for the bundled DirectXMath header.
// Annotations have no meaning on Linux, so they expand to nothing.

#define _In_
#define _Out_
#define _Inout_
#define _In_opt_
#define _Out_opt_
#define _Inout_opt_
#define _In_reads_(x)
#define _In_reads_bytes_(x)
#define _Out_writes_(x)
#define _Out_writes_bytes_(x)
#define _Inout_updates_(x)
#define _Out_writes_to_(x, y)
#define _Reserved_
#define _Success_(x)
#define _Check_return_
#define _Must_inspect_result_
#define _Use_decl_annotations_
#define _Analysis_assume_(x) ((void)0)

#ifndef _MSC_VER
#define __declspec(x) __declspec_##x
#define __declspec_align(x) __attribute__((aligned(x)))
#define __declspec_selectany __attribute__((weak))
#define __declspec_deprecated(msg) __attribute__((deprecated(msg)))
#endif
