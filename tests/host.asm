; SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
; A tiny real-mode program for exercising the host without any game files.
bits 16
org -32
    db "MZ"
    dw (end-$$) % 512, (end-$$+511)/512
    dw 1, 2, 0x100, 0xffff
    dw 0, 0x1000, 0, 0, 0, 28, 0
    dw relocated, 0

start:
    push cs
    pop ds
    mov ax,cs
    cmp [relocated],ax
    jne fail

    ; The second independent divide must still go to vector zero.
    mov dx,divide
    mov ax,0x2500
    int 0x21
    xor bx,bx
    xor cx,cx
    div bl
    div bl
    cmp cx,2
    jne fail

    ; Map two logical EMS pages into the same window and back.
    mov bx,2
    mov ah,0x43
    int 0x67
    test ah,ah
    jnz fail
    mov ah,0x41
    int 0x67
    mov es,bx
    xor bx,bx
    mov ax,0x4400
    int 0x67
    mov word [es:0],123
    inc bx
    mov ax,0x4400
    int 0x67
    mov word [es:0],456
    dec bx
    mov ax,0x4400
    int 0x67
    cmp word [es:0],123
    jne fail

    ; Write one plane in unchained mode and read it back.
    mov ax,0x13
    int 0x10
    mov ax,0xa000
    mov es,ax
    mov dx,0x3c4
    mov ax,0x0604
    out dx,ax
    mov ax,0x0402
    out dx,ax
    mov byte [es:17],42
    mov dx,0x3ce
    mov ax,0x0204
    out dx,ax
    cmp byte [es:17],42
    jne fail
    mov ax,0x0104
    out dx,ax
    cmp byte [es:17],0
    jne fail

    ; Wait for the replayed left press. The far callback receives
    ; twice the pixel X and must not corrupt the interrupted registers.
    push cs
    pop es
    mov dx,mouse
    mov cx,2
    mov ax,0x0c
    int 0x33
    mov ax,0xbeef
    mov bx,0xf00d
.wait:
    cmp byte [pressed],0
    je .wait
    cmp ax,0xbeef
    jne fail
    cmp bx,0xf00d
    jne fail
    cmp byte [pressed],1
    jne fail

    ; Read from a nested directory on D: and modify an existing C: file.
    mov dx,cdname
    mov ax,0x3d00
    int 0x21
    jc fail
    mov bx,ax
    mov dx,buffer
    mov cx,4
    mov ah,0x3f
    int 0x21
    jc fail
    cmp ax,4
    jne fail
    ; This event is relative to opening the nested CD file.
.wait_key:
    mov ah,1
    int 0x16
    jz .wait_key
    cmp ah,0x39
    jne fail
    ; A CD handle is read-only, including zero-length truncation.
    xor cx,cx
    mov ah,0x40
    int 0x21
    jnc fail
    cmp ax,5
    jne fail
    mov dx,filename
    mov ax,0x3d02
    int 0x21
    jc fail
    mov bx,ax
    mov dx,buffer
    mov cx,4
    mov ah,0x40
    int 0x21
    jc fail

    ; List the files of both roots in alphabetical order.
    mov dx,dta
    mov ah,0x1a
    int 0x21
    mov dx,pattern
    xor cx,cx
    mov ah,0x4e
    mov si,'A'
.find:
    int 0x21
    jc fail
    mov ax,si
    cmp [dta+30],al
    jne fail
    inc si
    mov ah,0x4f
    cmp si,'F'
    jbe .find
    int 0x21
    jnc fail
    cmp ax,18
    jne fail

    ; A guest path must not escape the mounted drive.
    mov dx,escape
    mov ax,0x3d00
    int 0x21
    jnc fail
    mov ax,0x4c00
    int 0x21
fail:
    mov ax,0x4c01
    int 0x21
divide:
    push bp
    mov bp,sp
    add word [bp+2],2
    pop bp
    inc cx
    iret
mouse:
    mov byte [cs:pressed],2
    test ax,2
    jz .done
    cmp bx,1
    jne .done
    cmp cx,246
    jne .done
    cmp dx,67
    jne .done
    mov byte [cs:pressed],1
.done:
    retf
pressed: db 0
relocated: dw 0
cdname: db 'D:\f3cd\test.bin',0
filename: db 'C:\save.dat',0
escape: db '..\outside',0
pattern: db 'C:\*.rfm',0
buffer: dd 0
dta: times 43 db 0
end:
