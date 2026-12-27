
    .global _RTC_GetDateTime
    .text
    .align 4
_RTC_GetDateTime:
    mov.l .RtcDateTimeGate, r2
    mov.l .RtcDateTimeNumber, r0
    jmp @r2
    nop
    .align 4
.RtcDateTimeNumber:
    .long 0x000011E2
.RtcDateTimeGate:
    .long 0x80020070
