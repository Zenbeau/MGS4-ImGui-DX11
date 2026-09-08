.DATA

.CODE
ALIGN 16

EXTERN moduleBase : QWORD
EXTERN JumpBack5 : QWORD
EXTERN stealthCamo_Flag : BYTE

StealthCamo PROC
newmem:
  cmp byte ptr [stealthCamo_Flag],0
  je originalcode
  push rax
  mov rax,[moduleBase]
  mov dword ptr [rax + 23EB51D0h],512
  pop rax
  
originalcode:
  shl r8d,cl
  ;Original code:lea rax,[mgs4.exe+23EB51BC]
  mov rax,[moduleBase]
  lea rax,[rax + 23EB51BCh]
  mov eax,[rax+r9*4]
  jmp [JumpBack5]
StealthCamo ENDP
END