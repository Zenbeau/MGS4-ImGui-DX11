.DATA

.CODE
ALIGN 16

EXTERN JumpBack6 : QWORD
EXTERN pitch : QWORD

ViewAngles PROC
  lea r8,[rsi+40h]
  mov [pitch],r8
  mov rdx,rsi
  jmp [JumpBack6]

ViewAngles ENDP
END
