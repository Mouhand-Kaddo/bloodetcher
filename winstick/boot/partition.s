.code16
.globl _start
.set BASE, 0x7c00
.set DRIVE, BASE + 64
.set LOADER_SECTOR, BASE + 500
.set LOADER_SECTORS, BASE + 504
.set LOADER_SEGMENT, 0x2000
.set AT_ONCE, 32
.set TRIES, 5

_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $BASE, %sp
    movw $BASE, %bp
    sti
    cld
    movb %dl, DRIVE
    movl LOADER_SECTOR, %eax
    movl %eax, first_sector
    movw LOADER_SECTORS, %di
next_piece:
    movw $AT_ONCE, %cx
    cmpw %cx, %di
    jae read
    movw %di, %cx
read:
    movw $TRIES, %bx
try:
    movw %cx, sectors
    pushw %bx
    pushw %cx
    pushw %di
    movw $request, %si
    movb DRIVE, %dl
    movb $0x42, %ah
    int $0x13
    popw %di
    popw %cx
    popw %bx
    jnc was_read
    pushw %bx
    pushw %cx
    pushw %di
    xorw %ax, %ax
    movb DRIVE, %dl
    int $0x13
    popw %di
    popw %cx
    popw %bx
    decw %bx
    jnz try
    jmp give_up
was_read:
    movzwl %cx, %eax
    addl %eax, first_sector
    movw %cx, %ax
    shlw $5, %ax
    addw %ax, segment
    subw %cx, %di
    jnz next_piece
    movb DRIVE, %dl
    ljmp $LOADER_SEGMENT, $0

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
    .word 0
    .word 0
segment:
    .word LOADER_SEGMENT
first_sector:
    .long 0, 0
message:
    .asciz "\r\nThis computer could not read the stick. Try another USB port or stick.\r\n"
