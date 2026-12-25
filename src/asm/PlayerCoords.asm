.DATA

.CODE
ALIGN 16

EXTERN JumpBack7 : QWORD
EXTERN pCoords : QWORD
EXTERN controlledPlayerMotion : QWORD
EXTERN ProcessPickupNotices : PROC

PlayerCoords PROC
newmem:
  cmp rbx,[controlledPlayerMotion]
  jne originalcode

  push rax
  lea rax,[rbx+010h]
  mov [pCoords],rax
  pop rax

  ; This hook runs in the game's player-update thread. Preserve every volatile
  ; register used by the interrupted function while servicing pickup notices.
  pushfq
  push rax
  push rcx
  push rdx
  push r8
  push r9
  push r10
  push r11
  sub rsp,80h
  movdqu [rsp+20h],xmm0
  movdqu [rsp+30h],xmm1
  movdqu [rsp+40h],xmm2
  movdqu [rsp+50h],xmm3
  movdqu [rsp+60h],xmm4
  movdqu [rsp+70h],xmm5
  call ProcessPickupNotices
  movdqu xmm0,[rsp+20h]
  movdqu xmm1,[rsp+30h]
  movdqu xmm2,[rsp+40h]
  movdqu xmm3,[rsp+50h]
  movdqu xmm4,[rsp+60h]
  movdqu xmm5,[rsp+70h]
  add rsp,80h
  pop r11
  pop r10
  pop r9
  pop r8
  pop rdx
  pop rcx
  pop rax
  popfq

originalcode:
  movss dword ptr [rbx+018h],xmm2
  mov rdx,[rbx+00000198h]
  test rdx,rdx
  jmp [JumpBack7]

PlayerCoords ENDP
END
