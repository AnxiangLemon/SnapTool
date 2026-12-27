#include "../src/ocr.h"

using namespace snap::ocr_detail;

static DWORD WINAPI DelayedWorker(LPVOID p) {
    OcrTaskRef task(static_cast<OcrTaskData*>(p));
    if (task->refs != 1 || task->bgra[0] != 42) return 1;
    task->text = L"late result";
    return 0;
}

int main() {
    struct Case { UINT width, height, limit, expectedW, expectedH; };
    const Case cases[] = {
        {3840, 2160, 2600, 2600, 1463}, {2160, 3840, 2600, 1463, 2600},
        {3840, 2160, 10000, 3840, 2160}, {1080, 25000, 10000, 432, 10000},
        {100, 20, 2600, 200, 40}, {8000, 18, 10000, 10000, 23},
        {25001, 1, 10000, 10000, 1}, {4096, 400, 4096, 4096, 400},
    };
    for (auto c : cases) {
        FitOcrSize(c.width, c.height, c.limit);
        if (c.width != c.expectedW || c.height != c.expectedH) return 1;
    }

    // 明确先使调用方超时并退出，再允许工作线程访问任务，不依赖计时精度或 OCR 语言包。
    OcrTaskRef caller(new OcrTaskData);
    caller->bgra.reset(new BYTE[1]{42});
    HANDLE worker = CreateThread(nullptr, 0, DelayedWorker, caller->Share(), CREATE_SUSPENDED, nullptr);
    if (!worker) {
        ReleaseOcrTask{}(caller.get());
        return 2;
    }
    bool timedOut = WaitForSingleObject(worker, 0) == WAIT_TIMEOUT;
    caller.reset();
    DWORD code = 1;
    bool done = ResumeThread(worker) != DWORD(-1) && WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeThread(worker, &code) && code == 0;
    CloseHandle(worker);
    return timedOut && done ? 0 : 3;
}
