#ifndef SMARTTUBE_PS4_IME_DIALOG_H
#define SMARTTUBE_PS4_IME_DIALOG_H

#include <stdint.h>
#include <wchar.h>

/* OpenOrbis v0.5.1-compatible subset of Orbis IME dialog ABI.
 * Layout and enum values mirror OpenOrbis include/orbis/_types/ime_dialog.h.
 */
typedef enum {
    SMARTTUBE_DIALOG_OK = 0,
    SMARTTUBE_DIALOG_CANCEL = 1,
    SMARTTUBE_DIALOG_ABORT = 2
} SmartTubeImeDialogResultStatus;

typedef enum {
    SMARTTUBE_IME_TYPE_DEFAULT = 0
} SmartTubeImeType;

typedef enum {
    SMARTTUBE_IME_INPUT_DEFAULT = 0
} SmartTubeImeInput;

typedef enum {
    SMARTTUBE_IME_BUTTON_DEFAULT = 0,
    SMARTTUBE_IME_BUTTON_SEND = 1,
    SMARTTUBE_IME_BUTTON_SEARCH = 2
} SmartTubeImeButtonLabel;

typedef enum {
    SMARTTUBE_IME_STATUS_NONE = 0,
    SMARTTUBE_IME_STATUS_RUNNING = 1,
    SMARTTUBE_IME_STATUS_STOPPED = 2
} SmartTubeImeDialogStatus;

typedef enum {
    SMARTTUBE_IME_ALIGN_TOP = 0,
    SMARTTUBE_IME_ALIGN_CENTER = 1,
    SMARTTUBE_IME_ALIGN_BOTTOM = 2
} SmartTubeImeVAlignment;

typedef enum {
    SMARTTUBE_IME_ALIGN_LEFT = 0,
    SMARTTUBE_IME_ALIGN_HCENTER = 1,
    SMARTTUBE_IME_ALIGN_RIGHT = 2
} SmartTubeImeHAlignment;

typedef int (*SmartTubeImeTextFilter)(wchar_t *outText,
                                      uint32_t *outTextLength,
                                      const wchar_t *srcText,
                                      uint32_t srcTextLength);

typedef struct {
    SmartTubeImeDialogResultStatus endstatus;
    int8_t reserved[12];
} SmartTubeImeDialogResult;

typedef struct {
    uint32_t userId;
    SmartTubeImeType type;
    uint64_t supportedLanguages;
    SmartTubeImeButtonLabel enterLabel;
    SmartTubeImeInput inputMethod;
    SmartTubeImeTextFilter filter;
    uint32_t option;
    uint32_t maxTextLength;
    wchar_t *inputTextBuffer;
    float posx;
    float posy;
    SmartTubeImeHAlignment horizontalAlignment;
    SmartTubeImeVAlignment verticalAlignment;
    const wchar_t *placeholder;
    const wchar_t *title;
    int8_t reserved[16];
} SmartTubeImeDialogSetting;

#ifdef __cplusplus
extern "C" {
#endif
int32_t sceImeDialogInit(const SmartTubeImeDialogSetting *param, void *paramExtended);
SmartTubeImeDialogStatus sceImeDialogGetStatus(void);
int32_t sceImeDialogGetResult(SmartTubeImeDialogResult *result);
int32_t sceImeDialogTerm(void);
#ifdef __cplusplus
}
#endif

#endif
