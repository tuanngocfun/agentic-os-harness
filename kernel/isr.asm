[bits 32]
section .text

extern isr_handler
extern keyboard_handler
extern timer_handler
extern timer_interrupt
extern syscall_dispatch
extern process_complete_context_switch
extern process_deliver_signals
extern exception_handler
extern page_fault_dispatch
extern exception_dispatch

; Vector and error code of the exception being entered. Exceptions arrive with
; interrupts off and the kernel does not nest them, so one slot is enough.
section .bss
exception_vector: resd 1
exception_error:  resd 1

section .text

; Accessed through SS because ring 3 may have loaded a null selector into DS,
; while SS always holds the kernel's own flat segment after a ring change.
%macro EXCEPTION_NOERRCODE 1
global isr_stub_%1
isr_stub_%1:
    mov dword [ss:exception_error], 0
    mov dword [ss:exception_vector], %1
    jmp exception_common
%endmacro

%macro EXCEPTION_ERRCODE 1
global isr_stub_%1
isr_stub_%1:
    pop dword [ss:exception_error]
    mov dword [ss:exception_vector], %1
    jmp exception_common
%endmacro

; Build the canonical struct interrupt_frame and load kernel segments.
%macro SAVE_FRAME 0
    sub esp, 4
    mov word [esp], ds
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], es
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], fs
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], gs
    mov word [esp + 2], 0
    pusha

    cld
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
%endmacro

%macro RESTORE_FRAME 0
    popa
    push eax

    mov ax, [esp + 4]
    mov gs, ax
    mov ax, [esp + 8]
    mov fs, ax
    mov ax, [esp + 12]
    mov es, ax
    mov ax, [esp + 16]
    mov ds, ax

    pop eax
    add esp, 16
    iretd
%endmacro

EXCEPTION_NOERRCODE 0
EXCEPTION_NOERRCODE 1
EXCEPTION_NOERRCODE 3
EXCEPTION_NOERRCODE 4
EXCEPTION_NOERRCODE 5
EXCEPTION_NOERRCODE 6
EXCEPTION_NOERRCODE 7
EXCEPTION_ERRCODE   10
EXCEPTION_ERRCODE   11
EXCEPTION_ERRCODE   12
EXCEPTION_ERRCODE   13
EXCEPTION_NOERRCODE 16
EXCEPTION_ERRCODE   17
EXCEPTION_NOERRCODE 19

exception_common:
    SAVE_FRAME

    mov edx, esp
    push dword [exception_error]
    push dword [exception_vector]
    push edx
    call exception_dispatch
    add esp, 12

    test eax, eax
    jz .no_runnable_process
    mov esp, eax
    call process_complete_context_switch
    RESTORE_FRAME

.no_runnable_process:
    cli
.halt:
    hlt
    jmp .halt

; Vectors left at zero are either reserved, NMI/double fault (not recoverable
; without a separate stack), or handled by a dedicated stub (page fault).
section .rodata
global exception_stub_table
exception_stub_table:
    dd isr_stub_0, isr_stub_1, 0, isr_stub_3
    dd isr_stub_4, isr_stub_5, isr_stub_6, isr_stub_7
    dd 0, 0, isr_stub_10, isr_stub_11
    dd isr_stub_12, isr_stub_13, 0, 0
    dd isr_stub_16, isr_stub_17, 0, isr_stub_19
    times 12 dd 0

section .text

global isr_stub_14
isr_stub_14:
    sub esp, 4
    mov word [esp], ds
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], es
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], fs
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], gs
    mov word [esp + 2], 0
    pusha

    ; Remove the CPU error-code slot while preserving a canonical frame.
    mov eax, [esp + 48]
    mov edx, [esp + 52]
    mov [esp + 48], edx
    mov edx, [esp + 56]
    mov [esp + 52], edx
    test dl, 3
    mov edx, [esp + 60]
    mov [esp + 56], edx
    jz .frame_ready
    mov edx, [esp + 64]
    mov [esp + 60], edx
    mov edx, [esp + 68]
    mov [esp + 64], edx

.frame_ready:
    cld
    mov ebp, eax
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    mov edx, esp
    push ebp
    push edx
    call page_fault_dispatch
    add esp, 8

    test eax, eax
    jz .no_runnable_process
    mov esp, eax
    call process_complete_context_switch

    popa
    push eax

    mov ax, [esp + 4]
    mov gs, ax
    mov ax, [esp + 8]
    mov fs, ax
    mov ax, [esp + 12]
    mov es, ax
    mov ax, [esp + 16]
    mov ds, ax

    pop eax
    add esp, 16
    iretd

.no_runnable_process:
    cli
.halt:
    hlt
    jmp .halt

global isr_stub_32
isr_stub_32:
    sub esp, 4
    mov word [esp], ds
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], es
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], fs
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], gs
    mov word [esp + 2], 0
    pusha

    cld
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp
    call timer_interrupt
    add esp, 4

    mov esp, eax
    call process_complete_context_switch
    mov al, 0x20
    out 0x20, al

    popa
    push eax

    mov ax, [esp + 4]
    mov gs, ax
    mov ax, [esp + 8]
    mov fs, ax
    mov ax, [esp + 12]
    mov es, ax
    mov ax, [esp + 16]
    mov ds, ax

    pop eax
    add esp, 16
    iretd

global isr_stub_33
isr_stub_33:
    SAVE_FRAME
    call keyboard_handler
    push dword 33
    call isr_handler
    add esp, 4
    ; PS/2 Ctrl-C may have queued SIGINT for the interrupted user task.
    ; Deliver it before returning to an instruction which could block.
    test byte [esp + 52], 3
    jz .kernel
    push esp
    call process_deliver_signals
    add esp, 4
    jmp isr_stub_128.resume
.kernel:
    RESTORE_FRAME

global isr_stub_128
isr_stub_128:
    sub esp, 4
    mov word [esp], ds
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], es
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], fs
    mov word [esp + 2], 0
    sub esp, 4
    mov word [esp], gs
    mov word [esp + 2], 0
    pusha

    cld
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push esp
    call syscall_dispatch
    add esp, 4

.resume:
    test eax, eax
    jz .no_runnable_process
    mov esp, eax
    call process_complete_context_switch

    popa
    push eax

    mov ax, [esp + 4]
    mov gs, ax
    mov ax, [esp + 8]
    mov fs, ax
    mov ax, [esp + 12]
    mov es, ax
    mov ax, [esp + 16]
    mov ds, ax

    pop eax
    add esp, 16
    iretd

.no_runnable_process:
    cli
.halt:
    hlt
    jmp .halt
