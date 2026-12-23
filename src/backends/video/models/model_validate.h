/*
 * Makroncast - model_validate.h
 *
 * Load-time validation of alias model files (MD2 and MCMD2 containers).
 * Pure libc/file-format logic (no engine calls) so mcmd2lab can compile
 * and exercise the real implementation.
 */

#ifndef SRC_BACKENDS_VIDEO_MODELS_MODEL_VALIDATE_H_
#define SRC_BACKENDS_VIDEO_MODELS_MODEL_VALIDATE_H_

#include "../../../common/header/shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/mcmd.h"

/* Validate a raw little-endian MD2 file before any in-place parsing.
 * Checks header counts, section spans, framesize and the glcmd stream
 * (structure and vertex indices). Returns 1 when acceptably valid. */
int Alias_MD2ValidateFile(const byte *buffer, int filelen);

/* Validate a raw little-endian glcmd stream. Accepts legacy fans and
 * precooked strips; trailing garbage after the terminator is tolerated
 * (renderers stop at the first 0). Returns 1 when valid. */
int Alias_GlcmdsValidBytes(const byte *cmds, int num_glcmds, int num_xyz);

/* Validate a raw little-endian MCMD2 container before the decoder reads
 * offsets/groups/framedir/records. Returns 1 when valid. */
int Alias_MCMDContainerValid(const byte *buffer, long size);

#endif /* SRC_BACKENDS_VIDEO_MODELS_MODEL_VALIDATE_H_ */
