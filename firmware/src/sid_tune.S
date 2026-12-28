// The SID player's tune, built in: CMakeLists.txt passes the file as SID_FILE (CONSOLE_SID_FILE)
    .section .rodata.sid_tune, "a"
    .balign 4
    .global sid_tune
sid_tune:
    .incbin SID_FILE
    .global sid_tune_end
sid_tune_end:
