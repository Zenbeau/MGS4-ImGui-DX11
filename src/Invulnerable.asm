.data

.code
ALIGN 16

EXTERN moduleBase : QWORD
EXTERN JumpBack0 : QWORD
EXTERN invulnerable_Flag : BYTE

Invulnerable PROC
newmem:
  cmp [invulnerable_Flag],0
  je originalcode
  ret

originalcode:
  mov rax,rsp
  push rbp
  push rbx
  push rsi
  push rdi
  lea rbp,[rax-5Fh]
  sub rsp,000000D8h
  jmp [JumpBack0]

Invulnerable ENDP
END