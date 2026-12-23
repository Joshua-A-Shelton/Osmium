#include "core/File.h"
#include "project/Trash.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>

#include <format>
#include <system_error>

namespace osmium::project {

namespace {

std::unexpected<Error> failure(const std::filesystem::path& path, HRESULT result)
{
    return fail(ErrorCode::FileSystem, std::format("couldn't move '{}' to the Recycle Bin: {}", pathText(path),
                                                   std::system_category().message(static_cast<int>(result))));
}

// What Windows gives out must be released.
template <class T>
struct ComPointer
{
    T* pointer = nullptr;
    ComPointer() = default;
    ComPointer(const ComPointer&) = delete;
    ComPointer& operator=(const ComPointer&) = delete;
    ~ComPointer()
    {
        if (pointer)
        {
            pointer->Release();
        }
    }
};

// Windows tells it what it's about to do. Without a Recycle Bin for a file it
// would delete it for good, without asking: that's stopped here.
class OnlyRecycle : public IFileOperationProgressSink
{
public:
    bool stopped = false;
    HRESULT result = S_OK; // of deleting

    // It lives on the stack, so nothing is counted.
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return 1;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        return 1;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        bool known = id == __uuidof(IUnknown) || id == __uuidof(IFileOperationProgressSink);
        *out = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD flags, IShellItem*) override
    {
        stopped |= (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) == 0;
        return stopped ? E_ABORT : S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem*, HRESULT deleted, IShellItem*) override
    {
        result = FAILED(deleted) ? deleted : result;
        return S_OK;
    }

    // The rest doesn't matter here.
    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }
};

// The calling thread must be ready for COM.
Result<bool> recycle(const std::filesystem::path& path)
{
    OnlyRecycle sink; // outlives the operation, which refers to it
    ComPointer<IFileOperation> operation;
    ComPointer<IShellItem> item;
    HRESULT result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation.pointer));
    if (SUCCEEDED(result))
    {
        result = operation.pointer->SetOperationFlags(FOF_ALLOWUNDO | FOF_NO_UI | FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE);
    }
    if (SUCCEEDED(result))
    {
        result = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item.pointer));
    }
    if (SUCCEEDED(result))
    {
        result = operation.pointer->DeleteItem(item.pointer, &sink);
    }
    if (SUCCEEDED(result))
    {
        result = operation.pointer->PerformOperations();
    }
    if (sink.stopped)
    {
        return false;
    }
    BOOL aborted = FALSE;
    if (SUCCEEDED(result) && FAILED(sink.result))
    {
        result = sink.result;
    }
    if (SUCCEEDED(result) && SUCCEEDED(operation.pointer->GetAnyOperationsAborted(&aborted)) && aborted)
    {
        result = E_ABORT;
    }
    return SUCCEEDED(result) ? Result<bool>(true) : failure(path, result);
}

} // namespace

Result<bool> moveToTrash(const std::filesystem::path& path)
{
    HRESULT ready = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(ready))
    {
        return failure(path, ready);
    }
    std::filesystem::path plain = path;
    plain.make_preferred(); // the shell knows only backslashes
    Result<bool> moved = recycle(plain);
    CoUninitialize();
    return moved;
}

} // namespace osmium::project
