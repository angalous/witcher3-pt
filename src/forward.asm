option casemap:none
EXTERN ResolveForward:PROC
PUBLIC Forward1
PUBLIC Forward2
PUBLIC Forward3
PUBLIC Forward4
PUBLIC Forward5
PUBLIC Forward6
PUBLIC Forward7
PUBLIC Forward8
PUBLIC Forward9
PUBLIC Forward10
PUBLIC Forward11
PUBLIC Forward12
PUBLIC Forward13
PUBLIC Forward14
PUBLIC Forward15
PUBLIC Forward16
PUBLIC Forward17
PUBLIC Forward18
PUBLIC Forward19
PUBLIC Forward20
PUBLIC Forward21
PUBLIC Forward24
PUBLIC Forward25
PUBLIC Forward26
PUBLIC Forward27
PUBLIC Forward28
PUBLIC Forward29
PUBLIC Forward30
PUBLIC Forward31
PUBLIC Forward32
PUBLIC Forward33
PUBLIC Forward34
PUBLIC Forward35
PUBLIC Forward36
PUBLIC Forward37
PUBLIC Forward38
PUBLIC Forward39
PUBLIC Forward40
PUBLIC Forward41
PUBLIC Forward42
PUBLIC Forward43
PUBLIC Forward44
PUBLIC Forward45
PUBLIC Forward46
PUBLIC Forward47
PUBLIC Forward48
PUBLIC Forward49
PUBLIC Forward50
PUBLIC Forward51
.code
Forward1 PROC
  mov r10d, 1
  jmp ForwardCommon
Forward1 ENDP
Forward2 PROC
  mov r10d, 2
  jmp ForwardCommon
Forward2 ENDP
Forward3 PROC
  mov r10d, 3
  jmp ForwardCommon
Forward3 ENDP
Forward4 PROC
  mov r10d, 4
  jmp ForwardCommon
Forward4 ENDP
Forward5 PROC
  mov r10d, 5
  jmp ForwardCommon
Forward5 ENDP
Forward6 PROC
  mov r10d, 6
  jmp ForwardCommon
Forward6 ENDP
Forward7 PROC
  mov r10d, 7
  jmp ForwardCommon
Forward7 ENDP
Forward8 PROC
  mov r10d, 8
  jmp ForwardCommon
Forward8 ENDP
Forward9 PROC
  mov r10d, 9
  jmp ForwardCommon
Forward9 ENDP
Forward10 PROC
  mov r10d, 10
  jmp ForwardCommon
Forward10 ENDP
Forward11 PROC
  mov r10d, 11
  jmp ForwardCommon
Forward11 ENDP
Forward12 PROC
  mov r10d, 12
  jmp ForwardCommon
Forward12 ENDP
Forward13 PROC
  mov r10d, 13
  jmp ForwardCommon
Forward13 ENDP
Forward14 PROC
  mov r10d, 14
  jmp ForwardCommon
Forward14 ENDP
Forward15 PROC
  mov r10d, 15
  jmp ForwardCommon
Forward15 ENDP
Forward16 PROC
  mov r10d, 16
  jmp ForwardCommon
Forward16 ENDP
Forward17 PROC
  mov r10d, 17
  jmp ForwardCommon
Forward17 ENDP
Forward18 PROC
  mov r10d, 18
  jmp ForwardCommon
Forward18 ENDP
Forward19 PROC
  mov r10d, 19
  jmp ForwardCommon
Forward19 ENDP
Forward20 PROC
  mov r10d, 20
  jmp ForwardCommon
Forward20 ENDP
Forward21 PROC
  mov r10d, 21
  jmp ForwardCommon
Forward21 ENDP
Forward24 PROC
  mov r10d, 24
  jmp ForwardCommon
Forward24 ENDP
Forward25 PROC
  mov r10d, 25
  jmp ForwardCommon
Forward25 ENDP
Forward26 PROC
  mov r10d, 26
  jmp ForwardCommon
Forward26 ENDP
Forward27 PROC
  mov r10d, 27
  jmp ForwardCommon
Forward27 ENDP
Forward28 PROC
  mov r10d, 28
  jmp ForwardCommon
Forward28 ENDP
Forward29 PROC
  mov r10d, 29
  jmp ForwardCommon
Forward29 ENDP
Forward30 PROC
  mov r10d, 30
  jmp ForwardCommon
Forward30 ENDP
Forward31 PROC
  mov r10d, 31
  jmp ForwardCommon
Forward31 ENDP
Forward32 PROC
  mov r10d, 32
  jmp ForwardCommon
Forward32 ENDP
Forward33 PROC
  mov r10d, 33
  jmp ForwardCommon
Forward33 ENDP
Forward34 PROC
  mov r10d, 34
  jmp ForwardCommon
Forward34 ENDP
Forward35 PROC
  mov r10d, 35
  jmp ForwardCommon
Forward35 ENDP
Forward36 PROC
  mov r10d, 36
  jmp ForwardCommon
Forward36 ENDP
Forward37 PROC
  mov r10d, 37
  jmp ForwardCommon
Forward37 ENDP
Forward38 PROC
  mov r10d, 38
  jmp ForwardCommon
Forward38 ENDP
Forward39 PROC
  mov r10d, 39
  jmp ForwardCommon
Forward39 ENDP
Forward40 PROC
  mov r10d, 40
  jmp ForwardCommon
Forward40 ENDP
Forward41 PROC
  mov r10d, 41
  jmp ForwardCommon
Forward41 ENDP
Forward42 PROC
  mov r10d, 42
  jmp ForwardCommon
Forward42 ENDP
Forward43 PROC
  mov r10d, 43
  jmp ForwardCommon
Forward43 ENDP
Forward44 PROC
  mov r10d, 44
  jmp ForwardCommon
Forward44 ENDP
Forward45 PROC
  mov r10d, 45
  jmp ForwardCommon
Forward45 ENDP
Forward46 PROC
  mov r10d, 46
  jmp ForwardCommon
Forward46 ENDP
Forward47 PROC
  mov r10d, 47
  jmp ForwardCommon
Forward47 ENDP
Forward48 PROC
  mov r10d, 48
  jmp ForwardCommon
Forward48 ENDP
Forward49 PROC
  mov r10d, 49
  jmp ForwardCommon
Forward49 ENDP
Forward50 PROC
  mov r10d, 50
  jmp ForwardCommon
Forward50 ENDP
Forward51 PROC
  mov r10d, 51
  jmp ForwardCommon
Forward51 ENDP
ForwardCommon PROC FRAME
  sub rsp, 0A8h
  .allocstack 0A8h
  .endprolog
  mov [rsp+20h], rcx
  mov [rsp+28h], rdx
  mov [rsp+30h], r8
  mov [rsp+38h], r9
  movdqu [rsp+40h], xmm0
  movdqu [rsp+50h], xmm1
  movdqu [rsp+60h], xmm2
  movdqu [rsp+70h], xmm3
  mov ecx, r10d
  call ResolveForward
  mov rcx, [rsp+20h]
  mov rdx, [rsp+28h]
  mov r8, [rsp+30h]
  mov r9, [rsp+38h]
  movdqu xmm0, [rsp+40h]
  movdqu xmm1, [rsp+50h]
  movdqu xmm2, [rsp+60h]
  movdqu xmm3, [rsp+70h]
  add rsp, 0A8h
  jmp rax
ForwardCommon ENDP
END
