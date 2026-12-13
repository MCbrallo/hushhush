/*
 * hushhush doctor: watch the desktop for a while and report every console
 * window that appears, which program it belongs to and which processes
 * started that program. The window hooks exist only while the command runs.
 */
#ifndef HUSHHUSH_DOCTOR_H
#define HUSHHUSH_DOCTOR_H

/* Watches for `seconds`, or until Ctrl+C, then prints the report. */
int doctor(unsigned seconds);

#endif
