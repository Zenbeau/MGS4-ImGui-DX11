.DATA

.CODE
ALIGN 16

EXTERN JumpBack16 : QWORD
EXTERN infiniteAmmo_Flag : BYTE

InfiniteAmmoT PROC
newmem:
  cmp byte ptr [infiniteAmmo_Flag],0
  je originalcode
  cmovne ax,[r8+000000A0h]
  ;mov ax,500
  ;mov [r8+A0h],ax
  jmp [JumpBack16]

originalcode:
  cmovne ax,[r8+000000A0h]
  mov [r8+000000A0h],ax  ;original code
  jmp [JumpBack16]

InfiniteAmmoT ENDP
END