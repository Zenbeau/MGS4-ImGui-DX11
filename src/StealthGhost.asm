.DATA

.CODE
ALIGN 16

EXTERN JumpBack18 : QWORD
EXTERN Stealth_Ghost_Flag : BYTE

StealthGhost PROC
newmem:
  cmp byte ptr [Stealth_Ghost_Flag],0
  je originalcode
  ;jmp mgs4.exe+B435E0  ;could just do this too instead of xor and ret
  xor eax,eax
  ret
  
originalcode:
  push rbp
  push rsi
  push rdi
  push r14
  sub rsp,68h
  xor r14d,r14d
  mov rdi,rdx
  jmp [JumpBack18]

StealthGhost ENDP
END