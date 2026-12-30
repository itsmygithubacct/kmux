/* SPDX-License-Identifier: MIT */
#ifndef KMUX_FILES_H
#define KMUX_FILES_H
#include "model.h"
/* Reads and writes of whole files, done by the client process if there is one, so that "-" is its
 * stdin or stdout and rights are the user's; else by the server. path is already absolute or "-".
 * The callback can come before the call returns. */
typedef void (*KmFileDone)(void *data, int error /* errno, 0 if fine */, KmBuf *contents /* of a read */);
void km_file_read(KmClient * /* may be NULL */, const char *path, KmFileDone, void *data);
void km_file_write(KmClient *, const char *path, bool append, const void *, size_t, KmFileDone /* may be NULL */, void *data);
/* The same, but part gets what has come each time something comes. If it returns false no more is read, and the error is
 * ECANCELED. The contents of KmFileDone are empty. */
typedef bool (*KmFilePart)(void *data, KmBuf *contents);
void km_file_read_parts(KmClient *, const char *path, KmFilePart, KmFileDone, void *data);
char *km_file_path(KmClient *, const char *path); /* from the client's folder; caller frees */
void km_files_received(KmClient *, const KmMessage *); /* FILE_DATA and FILE_END */
void km_files_lost(KmClient *);                   /* ends what is open with EINTR */
bool km_files_idle(const KmClient *);             /* nothing is open */
#endif
