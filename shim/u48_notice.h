/*
 * u48_notice.h - the Retry / Ignore question shown while the adapter is
 * disconnected.
 */
#ifndef U48_NOTICE_H
#define U48_NOTICE_H

/* Shows text in a message box with the buttons Retry and Ignore, owned by
   the calling thread's active window. While it is open, present() is
   called every 250 ms; when it turns from 0 to 1 (the adapter has been
   plugged in), Retry is pressed by itself. present may be NULL.
   Returns 1 for Retry, 0 for Ignore (or closing the box). */
int u48_ask_retry_ignore(const char *text, int (*present)(void));

/* Shows text in a message box with an OK button, owned by the calling
   thread's active window, and waits for OK. */
void u48_tell(const char *text);

#endif
