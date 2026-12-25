; Program entry. The kernel leaves argc, argv[], NULL, envp[], NULL at ESP.
[bits 32]
section .text.start
global _start
extern main
extern exit

_start:
    xor ebp, ebp
    mov eax, [esp]              ; argc
    lea ebx, [esp + 4]          ; argv
    and esp, 0xFFFFFFF0
    sub esp, 8
    push ebx
    push eax
    call main
    push eax
    call exit
    ud2
