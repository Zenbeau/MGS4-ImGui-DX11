.DATA

.CODE
ALIGN 16

EXTERN JumpBack1 : QWORD
EXTERN infiniteHP_Flag : BYTE
EXTERN playerHealthOffset : QWORD

InfiniteHealth PROC
newmem:
  push rax
  mov rax,[playerHealthOffset]
  cmp byte ptr [infiniteHP_Flag],0
  je originalcode
  mov cx, word ptr [r9+rax+2]

originalcode:
  mov [r9+rax],cx
  pop rax
  test byte ptr [rdi+00000204h],04
  jmp [JumpBack1]

InfiniteHealth ENDP
END
