@ svcControlService: SVC propia de Luma3DS (0xB0). Se usa para tomar una sesión de pm:app
@ y lanzar el módulo de segundo plano. Result svcControlService(u32 op, ...);
.arm
.balign 4
.section .text.svcControlService, "ax", %progbits
.global svcControlService
.type svcControlService, %function
svcControlService:
    svc 0xB0
    bx lr
