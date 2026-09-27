.DATA

.CODE
ALIGN 16

EXTERN JumpBack5 : QWORD
EXTERN stealthCamo_Flag : BYTE
EXTERN stealthCamoDefaultBits : QWORD

StealthCamo PROC
  cmp byte ptr [stealthCamo_Flag],0
  je originalcode
  cmp ecx,0A9h
  jne originalcode
  mov eax,200h
  ret

originalcode:
  mov rax,[stealthCamoDefaultBits]
  mov eax,[rax]
  jmp [JumpBack5]
StealthCamo ENDP
END
