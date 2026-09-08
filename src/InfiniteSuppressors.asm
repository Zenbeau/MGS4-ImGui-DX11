.DATA

.CODE
ALIGN 16

EXTERN JumpBack8 : QWORD
EXTERN InfiniteSuppressors_Flag : BYTE

InfiniteSuppressors PROC
newmem:
  cmp byte ptr [InfiniteSuppressors_Flag],0
  je originalcode
  dec word ptr [rax+30h]
  lea rdx,[rcx+rcx*2]
  ;mov word ptr [rdi+rdx*8+0A0h],300  ;modified code
  jmp [JumpBack8]

originalcode:
  dec word ptr [rax+30h]
  lea rdx,[rcx+rcx*2]
  dec word ptr [rdi+rdx*8+000000A0h]  ;original code
  jmp [JumpBack8]

InfiniteSuppressors ENDP
END