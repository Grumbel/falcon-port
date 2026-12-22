; SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
; Exercise the logo's VGA page and scanline changes without game data.
bits 16
org -32
    db "MZ"
    dw (end-$$) % 512, (end-$$+511)/512
    dw 0, 2, 0x100, 0xffff
    dw 0, 0x1000, 0, 0, 0, 28, 0, 0, 0

    mov ax,0x13
    int 0x10
    mov dx,0x3c4
    mov ax,0x0604               ; unchain
    out dx,ax
    mov dx,0x3d4
    mov ax,0x0014
    out dx,ax
    mov ax,0xe317               ; byte addressing
    out dx,ax
    mov ax,0x800c               ; page at 8000h
    out dx,ax
    mov ax,0x4009               ; one scanline per row
    out dx,ax

    mov dx,0x3c8
    mov al,1
    out dx,al
    inc dx
    mov si,colors
    push cs
    pop ds
    mov cx,6
    cld
    rep outsb
    mov ax,0xa000
    mov es,ax
    mov byte [es:0x8000+199*80+79],1
    mov byte [es:0x8000+399*80+79],2

.wait:
    mov ah,1
    int 0x16
    jz .wait
    mov dx,0x3d4
    mov ax,0x4109               ; restore two scanlines per row
    out dx,ax
.done:
    jmp .done
colors: db 63,0,0, 0,63,0
end:
