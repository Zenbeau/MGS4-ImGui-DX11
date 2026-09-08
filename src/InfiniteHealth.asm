.DATA

.CODE
ALIGN 16

EXTERN JumpBack1 : QWORD
EXTERN infiniteHP_Flag : BYTE

InfiniteHealth PROC
newmem:
  cmp byte ptr [infiniteHP_Flag],0
  je originalcode
  mov cx, word ptr [r9+0B48h+2]

originalcode:
  mov [r9+00000B48h],cx
  test byte ptr [rdi+00000204h],04
  jmp [JumpBack1]

InfiniteHealth ENDP
END