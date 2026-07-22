/*
 * PendSV_Handler / SVC_Handler - the only two places that touch a task's
 * R4-R11 by hand. Everything else (R0-R3, R12, LR, PC, xPSR) is saved
 * and restored automatically by the CPU on exception entry/return - see
 * docs/design.md for the full stack-frame picture.
 *
 * Both handlers are naked on purpose: a normal C function's compiler-
 * generated prologue/epilogue would push/pop registers and touch LR in
 * ways that would corrupt the manual EXC_RETURN handling below. Hand
 * assembly is the only way to get exact control here.
 */

	.syntax unified
	.cpu cortex-m3
	.thumb

	.extern current_task
	.extern scheduler_switch_task

	.section .text.PendSV_Handler, "ax", %progbits
	.global PendSV_Handler
	.thumb_func
	.type PendSV_Handler, %function
PendSV_Handler:
	/* --- save phase -----------------------------------------------
	 * On entry, hardware has already pushed {R0-R3,R12,LR,PC,xPSR}
	 * onto the outgoing task's own stack (PSP) - that part needs no
	 * help from us. We only need to save R4-R11 below it and record
	 * the resulting stack pointer in the outgoing task's TCB. */
	mrs     r0, psp                /* r0 = outgoing task's PSP (top of its hw frame) */
	ldr     r1, =current_task
	ldr     r2, [r1]               /* r2 = current_task (tcb_t *)                    */
	stmdb   r0!, {r4-r11}          /* push R4-R11 below the hw frame                 */
	str     r0, [r2]               /* current_task->sp = r0 (sp is tcb_t's 1st field) */

	/* --- pick the next task -----------------------------------------
	 * Plain C is safe here: r4-r11 and the outgoing task's sp are
	 * already stowed away, and lr (EXC_RETURN) is the only thing this
	 * call could clobber that we still need, so stash it. */
	push    {r1, lr}
	bl      scheduler_switch_task  /* current_task = next task to run */
	pop     {r1, lr}

	/* --- restore phase ------------------------------------------- */
	ldr     r2, [r1]               /* r2 = current_task, post-switch                 */
	ldr     r0, [r2]               /* r0 = incoming task's saved sp                  */
	ldmia   r0!, {r4-r11}          /* restore R4-R11                                 */
	msr     psp, r0                /* PSP now points at the incoming task's hw frame */
	isb
	bx      lr                     /* exception return: hw pops R0-R3,R12,LR,PC,xPSR */

	.size PendSV_Handler, . - PendSV_Handler

	.section .text.SVC_Handler, "ax", %progbits
	.global SVC_Handler
	.thumb_func
	.type SVC_Handler, %function
SVC_Handler:
	/* One-shot use: scheduler_start() points current_task at
	 * task_pool[0] and executes `svc 0` to bootstrap the very first
	 * task. There is no outgoing context to save - this is just
	 * PendSV_Handler's restore phase, run once at boot. */
	ldr     r1, =current_task
	ldr     r2, [r1]
	ldr     r0, [r2]
	ldmia   r0!, {r4-r11}
	msr     psp, r0
	isb
	ldr     lr, =0xFFFFFFFD        /* EXC_RETURN: Thread mode, use PSP, no FP */
	bx      lr

	.size SVC_Handler, . - SVC_Handler
