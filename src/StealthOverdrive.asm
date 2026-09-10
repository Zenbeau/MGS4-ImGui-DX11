.DATA

.CODE
ALIGN 16

EXTERN JumpBack17 : QWORD
EXTERN Stealth_Overdrive_Flag : BYTE
EXTERN callback1 : QWORD

StealthOverdrive PROC
newmem:
  cmp byte ptr [Stealth_Overdrive_Flag],0
  je originalcode
  xor eax,eax
  ret
  
originalcode:
  push rbx
  sub rsp,20h
  mov rbx,rcx
  call [callback1]  
  jmp [JumpBack17]

StealthOverdrive ENDP
END