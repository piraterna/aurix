/*********************************************************************************/
/* Module Name:  axapi.h */
/* Project:      AurixOS */
/*                                                                               */
/* Copyright (c) 2024-2026 Jozef Nagy */
/*                                                                               */
/* This source is subject to the MIT License. */
/* See License.txt in the root of this repository. */
/* All other rights reserved. */
/*                                                                               */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR */
/* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, */
/* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE */
/* AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER */
/* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, */
/* OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE */
/* SOFTWARE. */
/*********************************************************************************/

#ifndef _AURIX_AXAPI_H
#define _AURIX_AXAPI_H

#include <stddef.h>
#include <stdint.h>
#include <aurix/hardware.h>

struct axapi_export {
	const char *name;
	uintptr_t addr;
} __attribute__((packed));

struct axapi_import {
	const char *name;
	uintptr_t *target;
} __attribute__((packed));

#ifdef __KERNEL__
#define AXAPI_SYM(ret, name, args) ret name args;
#else
#define AXAPI_SYM(ret, name, args) extern ret(*name) args;
#endif

#include <aurix/axapi_defs.inc>

#undef AXAPI_SYM

#endif /* _AURIX_AXAPI_H */
