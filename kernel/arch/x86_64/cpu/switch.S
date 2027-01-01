/*********************************************************************************/
/* Module Name:  switch.S */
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

.intel_syntax noprefix
.section .text

.global switch_task
switch_task:
	mov [rdi + 8], rbx
	mov [rdi + 32], rbp
	mov [rdi + 88], r12
	mov [rdi + 96], r13
	mov [rdi + 104], r14
	mov [rdi + 112], r15
	mov [rdi + 176], rsp
	pushfq
	pop rax
	mov [rdi + 136], rax
	mov rax, [rdi + 192]
	test rax, rax
	jz .Lsave_done
	mov r8, rax
	mov rax, cr4
	bt rax, 18
	jnc .Lsave_fx
	xor ecx, ecx
	xgetbv
	xsave64 [r8]
	jmp .Lsave_done
.Lsave_fx:
	fxsave64 [r8]
.Lsave_done:

	mov rax, [rsi + 144]
	mov cr3, rax

	mov rbx, [rsi + 8]
	mov rbp, [rsi + 32]
	mov r12, [rsi + 88]
	mov r13, [rsi + 96]
	mov r14, [rsi + 104]
	mov r15, [rsi + 112]
	mov rsp, [rsi + 176]
	mov rax, [rsi + 192]
	test rax, rax
	jz .Lrestore_done
	mov r8, rax
	mov rax, cr4
	bt rax, 18
	jnc .Lrestore_fx
	xor ecx, ecx
	xgetbv
	xrstor64 [r8]
	jmp .Lrestore_done
.Lrestore_fx:
	fxrstor64 [r8]
.Lrestore_done:

	mov rax, [rsi + 152]
	mov rcx, 0xc0000100
	mov rdx, rax
	shr rdx, 32
	mov eax, eax
	wrmsr
	mov rax, [rsi + 160]
	mov rcx, 0xc0000101
	mov rdx, rax
	shr rdx, 32
	mov eax, eax
	wrmsr
	ret

.global thread_trampoline
thread_trampoline:
	call process_thread_enter_current
3:
	hlt
	jmp 3b

.global enter_usermode
enter_usermode:
	mov rcx, rdi
	mov rax, rsi
	mov rdi, rdx
	mov cr3, rdi
	mov ax, 0x18
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	push 0x1b
	push rsi
	push 0x202
	push 0x23
	push rcx
	xor rax, rax
	xor rbx, rbx
	xor rbp, rbp
	xor r12, r12
	xor r13, r13
	xor r14, r14
	xor r15, r15
	iretq

.section .note.GNU-stack,"",@progbits
