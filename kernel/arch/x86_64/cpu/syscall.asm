[section .text]

[extern syscall_kernel_stacks]
[extern x86_64_syscall_dispatch]

[global x86_64_syscall_entry]
x86_64_syscall_entry:
	push rsp
	push r12
	push r11
	push rcx
	push rax
	push rdi
	push rsi
	push rdx
	push r10
	push r8
	push r9
	mov r12,rsp

	mov ecx,0xc0000103
	rdmsr
	shl rax,3
	mov rsp,[rel syscall_kernel_stacks + rax]


	mov rdi,[r12+48]
	mov rsi,[r12+40]
	mov rdx,[r12+32]
	mov rcx,[r12+24]
	mov r8,[r12+16]
	mov r9,[r12+8]
	push qword [r12]

	call x86_64_syscall_dispatch
	add rsp,8

	mov rcx,[r12+56]
	mov r11,[r12+64]
	mov rsp,[r12+80]
	mov r12,[r12+72]
	db 0x48,0x0f,0x07
