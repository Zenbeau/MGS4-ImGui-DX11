.DATA

.CODE
ALIGN 16

EXTERN JumpBack15 : QWORD
EXTERN oht_Flag : BYTE

oht_Enemy PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  mov dword ptr [rbx+00000324h],0
  
originalcode:
  mov eax,[rbx+00000324h]
  neg eax
  movsxd rcx,eax
  sar rcx,3Fh
  jmp [JumpBack15]

oht_Enemy ENDP
END