.DATA

.CODE
ALIGN 16

EXTERN JumpBack19 : QWORD
EXTERN stealthCamo_Flag : BYTE

StealthCamoHud PROC
  cmp byte ptr [stealthCamo_Flag],0
  je originalcode
  cmp edx,0A9h
  jne originalcode
  cmp r8d,0AAh
  jne originalcode
  test r9d,r9d
  jne originalcode
  mov eax,1
  ret

originalcode:
  mov r9d,edx
  test edx,edx
  jmp [JumpBack19]
StealthCamoHud ENDP
END
