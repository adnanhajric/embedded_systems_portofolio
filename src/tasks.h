#ifndef TASKS_H
#define TASKS_H

/* Creates the demo tasks (A, B, C, idle) via task_create(). Must run
 * after scheduler_init() and before scheduler_start(). */
void tasks_init(void);

#endif /* TASKS_H */
