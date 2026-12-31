.code16
.globl _start
.set LOADED_AT, 0x7c00
.set ENTRIES, _start + 446
.set TRIES, 5

_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $LOADED_AT, %sp
    sti
    cld
    movw $LOADED_AT, %si
    movw $_start, %di
    movw $256, %cx
    rep movsw
    ljmp $0, $moved

moved:
    movw $ENTRIES, %si
    movw $4, %cx
find_active:
    testb $0x80, (%si)
    jnz load
    addw $16, %si
    loop find_active
    jmp give_up

load:
    movl 8(%si), %eax
    movl %eax, first_sector
    movw $TRIES, %di
read:
    pushw %dx
    pushw %si
    pushw %di
    movw $1, sectors
    movw $request, %si
    movb $0x42, %ah
    int $0x13
    popw %di
    popw %si
    popw %dx
    jnc check
    pushw %dx
    pushw %si
    pushw %di
    xorw %ax, %ax
    int $0x13
    popw %di
    popw %si
    popw %dx
    decw %di
    jnz read
    jmp give_up
check:
    cmpw $0xaa55, LOADED_AT + 510
    jne give_up
    ljmp $0, $LOADED_AT

give_up:
    movw $message, %si
next_letter:
    lodsb
    testb %al, %al
    jz rest
    movb $0x0e, %ah
    movw $7, %bx
    int $0x10
    jmp next_letter
rest:
    hlt
    jmp rest

request:
    .byte 16, 0
sectors:
    .word 1
    .word LOADED_AT, 0
first_sector:
    .long 0, 0
message:
    .asciz "\r\nThis computer could not read the stick. Try another USB port or stick.\r\n"
