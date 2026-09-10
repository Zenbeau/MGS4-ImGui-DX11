.DATA

.CODE
ALIGN 16

EXTERN JumpBack14 : QWORD
EXTERN KillAllEnemies_Flag : BYTE
EXTERN SleepAllEnemies_Flag : BYTE

EnemyState PROC
newmem:
  cmp byte ptr [KillAllEnemies_Flag],0
  je psyche
  mov dword ptr [rdi+314h],0  ;enemy health

psyche:
  cmp byte ptr [SleepAllEnemies_Flag],0
  je originalcode
  mov dword ptr [rdi+324h],0  ;enemy psyche

originalcode:
  mov eax,[rdi+00000324h]  ;original code
  neg eax
  movsxd  rcx,eax
  sar rcx,3Fh
  jmp [JumpBack14]

EnemyState ENDP
END