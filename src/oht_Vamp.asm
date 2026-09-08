.DATA

.CODE
ALIGN 16

EXTERN JumpBack11 : QWORD
EXTERN oht_Flag : BYTE

oht_Vamp PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  sar rcx,3Fh
  and ecx,eax
  xor ecx,ecx  ;modified code
  mov [rbx+00000324h],ecx  ;original code
  mov edx,ecx
  jmp [JumpBack11]

originalcode:
  sar rcx,3Fh
  and ecx,eax
  mov [rbx+00000324h],ecx  ;original code
  mov edx,ecx
  jmp [JumpBack11]

oht_Vamp ENDP
END