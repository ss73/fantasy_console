// The CPU benchmark's 64 KB test image, in writable RAM: the test writes to itself
    .section .data.cpubench_mem, "aw"
    .balign 4
    .global cpubench_mem
cpubench_mem:
    .incbin CPUBENCH_FILE
