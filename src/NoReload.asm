.DATA

.CODE
ALIGN 16

EXTERN moduleBase : QWORD
EXTERN JumpBack3 : QWORD
EXTERN NoReload_Flag : BYTE
EXTERN conditionaljumpA : QWORD

NoReload PROC
newmem:
  cmp byte ptr [NoReload_Flag],0
  je originalcode
  ;mov cx,30
  ;mov [rbx+30h],cx
  test r10d,r10d
  jng conditionA
    ;Original:mov rax,[mgs4.exe+1D85F18]
  mov rax,[moduleBase]
  mov rax,[rax + 1D85F18h]
  jmp [JumpBack3]

originalcode:
  mov [rbx+30h],cx  ;original code
  test r10d,r10d
  jng conditionA
    ;Original:mov rax,[mgs4.exe+1D85F18]
  mov rax,[moduleBase]
  mov rax,[rax + 1D85F18h]
  jmp [JumpBack3]

conditionA:
  jmp [conditionaljumpA]

NoReload ENDP
END