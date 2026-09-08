.DATA

.CODE
ALIGN 16

EXTERN JumpBack2 : QWORD
EXTERN stealthCamo_Flag : BYTE

NoAlerts PROC
newmem:
  cmp byte ptr [stealthCamo_Flag],0
  je originalcode
  ret

originalcode:
  mov [rsp+08],rcx
  push rbx
  sub rsp,00000090h
  mov rbx,rcx
  jmp [JumpBack2]

NoAlerts ENDP
END