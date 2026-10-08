.DATA

.CODE
ALIGN 16

EXTERN JumpBack13 : QWORD
EXTERN oht_Flag : BYTE
EXTERN beautyStressOffset : QWORD

oht_Beautys PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  xor eax,eax  ;modified code

originalcode:
  mov [rbp+0000031Ch],eax
  mov rdx,[beautyStressOffset]
  add [rdi+rdx],ebx
  mov edx,[rbp+0000031Ch]
  jmp [JumpBack13]

oht_Beautys ENDP
END
