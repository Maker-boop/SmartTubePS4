#include "av_player_abi.h"

int main(void) {
    return (sizeof(SceAvPlayerFrameInfo) == 40 &&
            sizeof(SceAvPlayerFrameInfoEx) == 104 &&
            offsetof(SceAvPlayerFrameInfo, pData) == 0 &&
            offsetof(SceAvPlayerFrameInfo, timeStamp) == 16 &&
            offsetof(SceAvPlayerFrameInfoEx, details) == 24) ? 0 : 1;
}
