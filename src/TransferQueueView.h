#pragma once

#include <windows.h>

class TransferQueue;

void ShowTransferQueueView(HWND owner, TransferQueue& queue, bool activate = true);
void RefreshTransferQueueView();
bool TranslateTransferQueueViewMessage(MSG& message);
void CloseTransferQueueView();
