.section .rodata
.balign 16
.global nexus_copy_start
.global nexus_copy_end

nexus_copy_start:
#ifdef COPY_FILE
.incbin COPY_FILE
#endif
nexus_copy_end:
.byte 0

.section .note.GNU-stack,"",@progbits
