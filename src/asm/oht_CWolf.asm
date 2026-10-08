.DATA

.CODE
ALIGN 16

EXTERN JumpBack10 : QWORD
EXTERN oht_Flag : BYTE

oht_CWolf PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  and eax,ecx
  mov rcx,rdi
  xor eax,eax  ;modified code
  mov [rbx+0000031Ch],eax  ;original code
  lea eax,[rdx+01]
  jmp [JumpBack10]

originalcode:
  and eax,ecx
  mov rcx,rdi
  mov [rbx+0000031Ch],eax  ;original code
  lea eax,[rdx+01]
  jmp [JumpBack10]

oht_CWolf ENDP
END