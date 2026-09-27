.DATA

.CODE
ALIGN 16

EXTERN JumpBack4 : QWORD
EXTERN infiniteAmmo_Flag : BYTE
EXTERN conditionaljumpAmmo : QWORD

InfiniteAmmoF PROC
newmem:
  cmp byte ptr [infiniteAmmo_Flag],0
  je originalcode
  ;mov ax,500
  ;mov [r8+000000A0h],ax
  test [rbx+02Ch],sil
  je conditionA
  jmp [JumpBack4]

originalcode:
  mov [r8+000000A0h],ax  ;original code
  test [rbx+02Ch],sil
  je conditionA
  jmp [JumpBack4]

conditionA:
  jmp [conditionaljumpAmmo]

InfiniteAmmoF ENDP
END
