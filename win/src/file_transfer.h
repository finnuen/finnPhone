#pragma once

#include <cstdint>
#include <string>
#include <windows.h>
#include <shellapi.h>

namespace fp {

class Conn;

// Files between the computer and the phone, over the control link.
// PC -> phone: a file dropped on the window lands in Download/finnPhone.
// phone -> PC: a shared file is saved into the folder chosen once.

// Makes the window accept dropped files.
void FileTransferInit(HWND hwnd);

// Sends everything a drop carried: folders go as their tree, file by file.
void HandleDroppedFiles(HDROP drop);

// Reads one FILE payload from the control connection and saves it. The bytes
// are consumed even when nothing can be saved, so the link keeps its place.
bool ReceiveFileFromPhone(Conn& conn, const std::string& name, uint64_t size);

// The window's half of "where do received files go": the control thread asks
// and waits while the window shows the folder picker.
void AnswerPickFolderRequest(HWND hwnd);

// Shows the folder picker and remembers the answer (File -> Change save
// folder). Called on the window thread.
void ChooseReceiveFolder(HWND hwnd);

}  // namespace fp
