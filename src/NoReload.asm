.DATA

.CODE
ALIGN 16

EXTERN JumpBack3 : QWORD
EXTERN NoReload_Flag : BYTE
EXTERN conditionaljumpA : QWORD
EXTERN noReloadData : QWORD

NoReload PROC
newmem:
  cmp byte ptr [NoReload_Flag],0
  je originalcode
  ;mov cx,30
  ;mov [rbx+30h],cx
  test r10d,r10d
  jng conditionA
  mov rax,[noReloadData]
  mov rax,[rax]
  jmp [JumpBack3]

originalcode:
  mov [rbx+30h],cx  ;original code
  test r10d,r10d
  jng conditionA
  mov rax,[noReloadData]
  mov rax,[rax]
  jmp [JumpBack3]

conditionA:
  jmp [conditionaljumpA]

NoReload ENDP
END
