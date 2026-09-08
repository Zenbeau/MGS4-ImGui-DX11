.DATA

.CODE
ALIGN 16

EXTERN JumpBack7 : QWORD
EXTERN speed1_Flag : BYTE
EXTERN pCoords : QWORD

PlayerCoords PROC
newmem:
  cmp byte ptr [speed1_Flag],0
  je originalcode
  
  cmp dword ptr [rbx+4D0h],1
  jne originalcode

  push rcx
  lea rcx,[rbx+010h]
  mov [pCoords],rcx
  pop rcx

originalcode:
  movss dword ptr [rbx+018h],xmm2
  mov rdx,[rbx+00000198h]
  test rdx,rdx
  jmp [JumpBack7]

PlayerCoords ENDP
END