.DATA

.CODE
ALIGN 16

EXTERN JumpBack9 : QWORD
EXTERN oht_Flag : BYTE

oht_OctRav PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  sar rcx,3Fh
  and ecx,eax
  add ecx,edx
  xor ecx,ecx  ;modified code
  mov [r8+0000031Ch],ecx  ;original code
  jmp [JumpBack9]

originalcode:
  sar rcx,3Fh
  and ecx,eax
  add ecx,edx
  mov [r8+0000031Ch],ecx  ;original code
  jmp [JumpBack9]

oht_OctRav ENDP
END