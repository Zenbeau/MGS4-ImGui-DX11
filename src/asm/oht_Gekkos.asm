.DATA

.CODE
ALIGN 16

EXTERN JumpBack12 : QWORD
EXTERN oht_Flag : BYTE

oht_Gekkos PROC
newmem:
  cmp byte ptr [oht_Flag],0
  je originalcode
  xor dx,dx  ;modified code

originalcode:
  mov [rdi+0000033Ch],dx  ;first leg
  mov [rdi+00000340h],dx  ;second leg
  movzx eax,word ptr [rdi+00000342h]
  jmp [JumpBack12]

oht_Gekkos ENDP
END