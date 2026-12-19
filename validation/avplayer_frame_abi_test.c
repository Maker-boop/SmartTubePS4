#include "av_player_abi.h"

int main(void) {
    return (sizeof(SceAvPlayerFrameInfo) == 40 &&
            sizeof(SceAvPlayerFrameInfoEx) == 104 &&
            offsetof(SceAvPlayerFrameInfo, pData) == 0 &&
            offsetof(SceAvPlayerFrameInfo, timeStamp) == 16 &&
            offsetof(SceAvPlayerFrameInfoEx, details) == 24 &&
            sizeof(SceAvPlayerStreamInfo) == 40 &&
            offsetof(SceAvPlayerStreamInfo, type) == 0 &&
            offsetof(SceAvPlayerStreamInfo, reserved) == 4 &&
            offsetof(SceAvPlayerStreamInfo, details) == 8 &&
            offsetof(SceAvPlayerStreamInfo, duration_ms) == 24 &&
            offsetof(SceAvPlayerStreamInfo, start_ms) == 32) ? 0 : 1;
}
