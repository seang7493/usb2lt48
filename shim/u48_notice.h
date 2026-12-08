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
   Returns 1 for Retry clicked by the user, 2 for Retry pressed by itself
   (the user may never have seen the box), 0 for Ignore (or closing it). */
int u48_ask_retry_ignore(const char *text, int (*present)(void));

/* Shows text in a message box with the buttons Abort, Retry and Ignore,
   owned by the calling thread's active window: for a program started
   while the adapter is held by another one (often a second copy started
   by mistake), which Abort lets end at once. Returns -1 for Abort, 1 for
   Retry, 0 for Ignore (or closing it). */
int u48_ask_abort_retry_ignore(const char *text);

/* Shows text in a message box with an OK button, topmost, from a thread of
   its own, and returns at once (the box stays until OK). Returns 1 if
   shown, 0 if an earlier one is still open (nothing shown), -1 if the
   thread could not be started. */
int u48_tell(const char *text);

/* Shows a question with the buttons Yes and No. Returns 1 for Yes. */
int u48_confirm(const char *text);

#endif
