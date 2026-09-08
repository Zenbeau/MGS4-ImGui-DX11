.DATA

.CODE
ALIGN 16

EXTERN moduleBase : QWORD
EXTERN JumpBack6 : QWORD
EXTERN speed1_Flag : BYTE
EXTERN pitch : QWORD

ViewAngles PROC
newmem:
  cmp byte ptr [speed1_Flag],0
  je originalcode
  mov [pitch],rcx
   
originalcode:
  movdqu [rcx+010h],xmm2
  ;Original code:movaps xmm2,[mgs4.exe+16620F0]
  push rax
  mov rax,[moduleBase]
  movaps xmm2,[rax + 16620F0h]
  pop rax
  pshufb xmm2,xmm15
  jmp [JumpBack6]

ViewAngles ENDP
END