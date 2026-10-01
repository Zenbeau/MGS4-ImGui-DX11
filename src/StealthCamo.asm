.DATA

.CODE
ALIGN 16

EXTERN JumpBack5 : QWORD
EXTERN stealthCamo_Flag : BYTE

StealthCamo PROC
  and dword ptr [rdx],eax
  mov r8d,[r9]
  cmp byte ptr [stealthCamo_Flag],0
  je originalcode
  cmp word ptr [rdx+1Eh],3F80h
  jne originalcode
  or dword ptr [rdx],200h

originalcode:
  jmp [JumpBack5]
StealthCamo ENDP
END
