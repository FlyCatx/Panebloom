// 音频、媒体、亮度和剪贴板服务。主要接口为 ToWide、ToUtf8、Trim。
#include "i18n/localization.h"
#include "system/system_services.h"

#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <optional>
#include <set>

#include "common/strings.h"

namespace dw::system {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring ToWide(const std::string& text) { return Utf8ToUtf16(text); }

std::string ToUtf8(const wchar_t* text) {
  return text ? Utf16ToUtf8(std::wstring(text)) : std::string();
}

std::string LowerAscii(const std::string& text) {
  std::string result = text;
  for (char& c : result) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return result;
}

std::string Trim(const std::string& text) {
  size_t start = 0;
  while (start < text.size() && (text[start] == ' ' || text[start] == '\t' ||
                                 text[start] == '\r' || text[start] == '\n')) {
    ++start;
  }
  size_t end = text.size();
  while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' ||
                         text[end - 1] == '\r' || text[end - 1] == '\n')) {
    --end;
  }
  return text.substr(start, end - start);
}

}  // namespace

// ---------------------------------------------------------------------------
// AudioService

struct AudioService::Impl {
  ComPtr<IMMDeviceEnumerator> enumerator;
  ComPtr<IMMDevice> device;
  ComPtr<IAudioEndpointVolume> volume;
  std::wstring endpoint;
  bool Bind() {
    if(!enumerator) return false;
    ComPtr<IMMDevice> next;
    LPWSTR id=nullptr;
    if(FAILED(enumerator->GetDefaultAudioEndpoint(eRender,eMultimedia,&next)) ||
       !next || FAILED(next->GetId(&id)) || !id) {
      volume.Reset(); device.Reset(); endpoint.clear(); return false;
    }
    std::wstring name(id);
    CoTaskMemFree(id);
    if(name==endpoint && volume) return true;
    volume.Reset();
    device=next;
    endpoint=name;
    return SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_ALL,nullptr,
        reinterpret_cast<void**>(volume.GetAddressOf())));
  }
};

AudioService::AudioService() = default;

AudioService::~AudioService() {
  impl_.reset();
  if (com_initialized_) CoUninitialize();
}

bool AudioService::Initialize(std::string* error) {
  impl_ = std::make_unique<Impl>();
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (SUCCEEDED(com)) {
    com_initialized_ = true;
  } else if (com != RPC_E_CHANGED_MODE) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCoreAudioComUnavailable);
    return false;
  }
  HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(impl_->enumerator.GetAddressOf()));
  if (FAILED(hr)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesAudioEnumeratorUnavailable);
    return false;
  }
  hr = impl_->enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia,
                                                  impl_->device.GetAddressOf());
  if (FAILED(hr)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesNoDefaultAudioDevice);
    return false;
  }
  hr = impl_->device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void**>(impl_->volume.GetAddressOf()));
  if (FAILED(hr)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesVolumeUnavailable);
    return false;
  }
  supported_ = true;
  Refresh();
  return true;
}

void AudioService::Refresh() {
  supported_=impl_ && impl_->Bind();
  if (!supported_) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_ = std::make_shared<AudioSnapshot>();
    return;
  }
  BOOL muted = FALSE;
  float volume = 0.0f;
  const HRESULT mute_hr = impl_->volume->GetMute(&muted);
  const HRESULT volume_hr = impl_->volume->GetMasterVolumeLevelScalar(&volume);
  auto snapshot = std::make_shared<AudioSnapshot>();
  snapshot->device=Utf16ToUtf8(impl_->endpoint);
  snapshot->valid = SUCCEEDED(mute_hr) && SUCCEEDED(volume_hr);
  snapshot->muted = muted != FALSE;
  snapshot->volume = std::clamp(volume, 0.0f, 1.0f);
  if (!snapshot->valid) snapshot->error = i18n::T(i18n::S::kSystemServicesAudioStatusUnavailable);
  std::lock_guard<std::mutex> lock(mutex_);
  snapshot_ = std::move(snapshot);
}

bool AudioService::SetMuted(bool muted, std::string* error) {
  const auto before=Snapshot();
  Refresh();
  if (!before->valid || !supported_ || before->device!=Snapshot()->device) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesAudioDeviceChangedRetry);
    return false;
  }
  if (FAILED(impl_->volume->SetMute(muted ? TRUE : FALSE, nullptr))) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotMute);
    return false;
  }
  Refresh();
  return true;
}

bool AudioService::ToggleMute(std::string* error) {
  const auto snapshot = Snapshot();
  return SetMuted(!snapshot->muted, error);
}

bool AudioService::SetVolume(float volume, std::string* error) {
  const auto before=Snapshot();
  Refresh();
  if (!before->valid || !supported_ || before->device!=Snapshot()->device) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesAudioDeviceChangedRetry);
    return false;
  }
  if (!std::isfinite(volume) || volume < 0.0f || volume > 1.0f) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesVolumeMustBe01);
    return false;
  }
  if (FAILED(impl_->volume->SetMasterVolumeLevelScalar(volume, nullptr))) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotSetVolume);
    return false;
  }
  Refresh();
  return true;
}

std::shared_ptr<const AudioSnapshot> AudioService::Snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_;
}

// ---------------------------------------------------------------------------
// BrightnessService

struct BrightnessService::Impl {
  ComPtr<IWbemLocator> locator;
  ComPtr<IWbemServices> services;
  std::wstring methods_path;
};

namespace {

int VariantToInt(const VARIANT& value) {
  switch (V_VT(&value)) {
    case VT_UI1: return V_UI1(&value);
    case VT_I1: return V_I1(&value);
    case VT_UI2: return V_UI2(&value);
    case VT_I2: return V_I2(&value);
    case VT_UI4: return static_cast<int>(V_UI4(&value));
    case VT_I4: return V_I4(&value);
    case VT_INT: return V_INT(&value);
    case VT_UINT: return static_cast<int>(V_UINT(&value));
    default: return -1;
  }
}

bool QueryBrightness(IWbemServices* services, int* percent) {
  if (!services || !percent) return false;
  IEnumWbemClassObject* enumerator = nullptr;
  BSTR language = SysAllocString(L"WQL");
  BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightness WHERE Active=TRUE");
  const HRESULT hr = services->ExecQuery(
      language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
      &enumerator);
  SysFreeString(language);
  SysFreeString(query);
  if (FAILED(hr) || !enumerator) return false;
  IWbemClassObject* object = nullptr;
  ULONG returned = 0;
  const HRESULT next = enumerator->Next(WBEM_INFINITE, 1, &object, &returned);
  enumerator->Release();
  if (FAILED(next) || returned == 0 || !object) {
    if (object) object->Release();
    return false;
  }
  VARIANT value;
  VariantInit(&value);
  const HRESULT get = object->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr);
  object->Release();
  const int parsed = SUCCEEDED(get) ? VariantToInt(value) : -1;
  VariantClear(&value);
  if (parsed < 0 || parsed > 100) return false;
  *percent = parsed;
  return true;
}

bool QueryMethodsPath(IWbemServices* services, std::wstring* path) {
  if (!services || !path) return false;
  IEnumWbemClassObject* enumerator = nullptr;
  BSTR language = SysAllocString(L"WQL");
  BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
  const HRESULT hr = services->ExecQuery(
      language, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
      &enumerator);
  SysFreeString(language);
  SysFreeString(query);
  if (FAILED(hr) || !enumerator) return false;
  IWbemClassObject* object = nullptr;
  ULONG returned = 0;
  const HRESULT next = enumerator->Next(WBEM_INFINITE, 1, &object, &returned);
  enumerator->Release();
  if (FAILED(next) || returned == 0 || !object) {
    if (object) object->Release();
    return false;
  }
  VARIANT value;
  VariantInit(&value);
  const HRESULT get = object->Get(L"__PATH", 0, &value, nullptr, nullptr);
  object->Release();
  if (FAILED(get) || V_VT(&value) != VT_BSTR || !V_BSTR(&value)) {
    VariantClear(&value);
    return false;
  }
  *path = V_BSTR(&value);
  VariantClear(&value);
  return !path->empty();
}

}  // namespace

BrightnessService::BrightnessService() = default;

BrightnessService::~BrightnessService() {
  impl_.reset();
  if (com_initialized_) CoUninitialize();
}

bool BrightnessService::Initialize(std::string* error) {
  impl_ = std::make_unique<Impl>();
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (SUCCEEDED(com)) {
    com_initialized_ = true;
  } else if (com != RPC_E_CHANGED_MODE) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesWmiComUnavailable);
    return false;
  }
  HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(impl_->locator.GetAddressOf()));
  if (FAILED(hr)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotCreateWmiLocator);
    return false;
  }
  BSTR namespaces = SysAllocString(L"ROOT\\WMI");
  hr = impl_->locator->ConnectServer(namespaces, nullptr, nullptr, nullptr, 0, nullptr,
                                     nullptr, impl_->services.GetAddressOf());
  SysFreeString(namespaces);
  if (FAILED(hr) || !impl_->services) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotConnectToWmi);
    return false;
  }
  CoSetProxyBlanket(impl_->services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                    RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
  int percent = 0;
  if (!QueryBrightness(impl_->services.Get(), &percent) ||
      !QueryMethodsPath(impl_->services.Get(), &impl_->methods_path)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesWmiBrightnessUnavailable);
    return false;
  }
  supported_ = true;
  auto snapshot = std::make_shared<BrightnessSnapshot>();
  snapshot->valid = true;
  snapshot->percent = percent;
  snapshot->generation = 1;
  std::lock_guard<std::mutex> lock(mutex_);
  snapshot_ = std::move(snapshot);
  return true;
}

bool BrightnessService::Refresh(std::string* error) {
  if (!impl_ || !impl_->services) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesBrightnessUnavailable);
    return false;
  }
  int percent = 0;
  std::wstring path;
  if (!QueryBrightness(impl_->services.Get(), &percent) || !QueryMethodsPath(impl_->services.Get(),&path)) {
    supported_=false;
    impl_->methods_path.clear();
    std::lock_guard lock(mutex_);
    snapshot_=std::make_shared<BrightnessSnapshot>();
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotReadBrightness);
    return false;
  }
  impl_->methods_path=path;
  supported_=true;
  auto snapshot = std::make_shared<BrightnessSnapshot>();
  snapshot->valid = true;
  snapshot->percent = percent;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot->generation = snapshot_->generation + 1;
    snapshot_ = snapshot;
  }
  return true;
}

bool BrightnessService::SetPercent(int percent, std::string* error) {
  if (!supported_ || !impl_ || !impl_->services || impl_->methods_path.empty()) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesBrightnessUnavailable);
    return false;
  }
  const auto target=impl_->methods_path;
  if(!Refresh(error) || target!=impl_->methods_path) {
    if(error) *error=i18n::T(i18n::S::kSystemServicesDisplayChangedRetry);
    return false;
  }
  percent = std::clamp(percent, 0, 100);
  BSTR path = SysAllocString(impl_->methods_path.c_str());
  ComPtr<IWbemClassObject> cls;
  // 从类定义获取方法签名，在选中的实例路径上执行。
  BSTR definition=SysAllocString(L"WmiMonitorBrightnessMethods");
  HRESULT hr = impl_->services->GetObject(definition, 0, nullptr, cls.GetAddressOf(), nullptr);
  SysFreeString(definition);
  if (FAILED(hr) || !cls) {
    SysFreeString(path);
    if (error) *error = i18n::T(i18n::S::kSystemServicesBrightnessMethodUnavailable);
    return false;
  }
  ComPtr<IWbemClassObject> in;
  hr = cls->GetMethod(L"WmiSetBrightness", 0, in.GetAddressOf(), nullptr);
  ComPtr<IWbemClassObject> arguments;
  if (SUCCEEDED(hr) && in) hr = in->SpawnInstance(0, arguments.GetAddressOf());
  if (SUCCEEDED(hr) && !arguments)hr=E_FAIL;
  if (SUCCEEDED(hr) && arguments) {
    VARIANT timeout;
    VariantInit(&timeout);
    V_VT(&timeout) = VT_I4;
    V_I4(&timeout) = 0;
    hr=arguments->Put(L"Timeout", 0, &timeout, 0);
    VARIANT brightness;
    VariantInit(&brightness);
    V_VT(&brightness) = VT_UI1;
    V_UI1(&brightness) = static_cast<BYTE>(percent);
    if(SUCCEEDED(hr))hr=arguments->Put(L"Brightness", 0, &brightness, 0);
    BSTR method = SysAllocString(L"WmiSetBrightness");
    ComPtr<IWbemClassObject> result;
    if(SUCCEEDED(hr))hr=impl_->services->ExecMethod(path,method,0,nullptr,arguments.Get(),result.GetAddressOf(),nullptr);
    if(SUCCEEDED(hr) && result){
      VARIANT status{};
      if(SUCCEEDED(result->Get(L"ReturnValue",0,&status,nullptr,nullptr)) && VariantToInt(status)>0)hr=E_FAIL;
      VariantClear(&status);
    }
    SysFreeString(method);
  }
  SysFreeString(path);
  if (FAILED(hr)) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotSetBrightness);
    return false;
  }
  return Refresh(error);
}

bool BrightnessService::Adjust(int delta, std::string* error) {
  const auto snapshot = Snapshot();
  if (!snapshot->valid) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesBrightnessUnavailable2);
    return false;
  }
  return SetPercent(snapshot->percent + delta, error);
}

std::shared_ptr<const BrightnessSnapshot> BrightnessService::Snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_;
}

// ---------------------------------------------------------------------------
// FolderService

FolderService::~FolderService() { Stop(); }

bool FolderService::Start(Callback callback, std::string* error) {
  if (running_) return true;
  callback_ = std::move(callback);
  stop_.store(false);
  running_ = true;
  thread_ = std::thread([this] { Run(); });
  if (!thread_.joinable()) {
    running_ = false;
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotStartFolderWorker);
    return false;
  }
  return true;
}

void FolderService::Stop() {
  if (!running_) return;
  stop_.store(true);
  wake_.notify_all();
  if (thread_.joinable()) thread_.join();
  running_ = false;
  std::lock_guard<std::mutex> lock(mutex_);
  cache_.clear();
}

void FolderService::Request(const std::string& path, bool force) {
  if (path.empty() || path.size() > 1024) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.path = path;
    pending_.generation = next_generation_++;
    pending_.force = force;
  }
  wake_.notify_one();
}

std::string FolderService::Parent(const std::string& path) {
  const std::filesystem::path parent = std::filesystem::path(ToWide(path)).parent_path();
  return parent.empty() ? std::string() : Utf16ToUtf8(parent.wstring());
}

std::shared_ptr<const FolderSnapshot> FolderService::Snapshot(const std::string& path) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto found = cache_.find(path);
  return found == cache_.end() ? nullptr : found->second;
}

void FolderService::Run() {
  while (!stop_.load()) {
    State request;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait_for(lock, std::chrono::milliseconds(500),
                     [this] { return stop_.load() || !pending_.path.empty(); });
      if (stop_.load()) break;
      if (pending_.path.empty()) continue;
      request = pending_;
      pending_.path.clear();
    }
    auto snapshot = std::make_shared<FolderSnapshot>();
    snapshot->generation = request.generation;
    snapshot->path = request.path;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (cache_.count(request.path) != 0 && !request.force) continue;
    }

    auto result = std::make_shared<FolderSnapshot>();
    result->generation = request.generation;
    result->path = request.path;
    std::error_code ec;
    const std::filesystem::path directory = std::filesystem::path(ToWide(request.path));
    if (!std::filesystem::is_directory(directory, ec)) {
      result->error = i18n::T(i18n::S::kSystemServicesFolderInaccessible);
    } else {
      std::vector<FolderEntry> entries;
      for (std::filesystem::directory_iterator it(directory, ec), end; it != end;
           it.increment(ec)) {
        if (ec) {
          result->error = i18n::T(i18n::S::kSystemServicesCannotReadFolder);
          break;
        }
        if (static_cast<int>(entries.size()) >= 500) {
          result->truncated = true;
          break;
        }
        std::error_code status_error;
        const auto status = it->symlink_status(status_error);
        if (status_error || std::filesystem::is_symlink(status)) continue;
        FolderEntry entry;
        entry.path = Utf16ToUtf8(it->path().wstring());
        entry.name = Utf16ToUtf8(it->path().filename().wstring());
        entry.directory = it->is_directory(status_error);
        if (!entry.directory) {
          const auto size = it->file_size(status_error);
          if (!status_error) entry.size = size;
        }
        entries.push_back(std::move(entry));
      }
      std::sort(entries.begin(), entries.end(), [](const FolderEntry& a, const FolderEntry& b) {
        if (a.directory != b.directory) return a.directory;
        return LowerAscii(a.name) < LowerAscii(b.name);
      });
      result->entries = std::move(entries);
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // 有更新的请求时丢弃本次结果，避免旧目录覆盖新选择。
      if (!pending_.path.empty() && pending_.generation != request.generation) continue;
      cache_[request.path] = result;
      while (cache_.size() > 8) cache_.erase(cache_.begin());
    }
    if (callback_) callback_();
  }
}

// ---------------------------------------------------------------------------
// ClipboardService

ClipboardService::~ClipboardService() {
  if (enabled_ && host_) RemoveClipboardFormatListener(host_);
}

bool ClipboardService::SetEnabled(bool enabled, std::string* error) {
  if (!host_) {
    if (error) *error = i18n::T(i18n::S::kSystemServicesClipboardHostUnavailable);
    return false;
  }
  if (enabled == enabled_) return true;
  if (enabled) {
    if (!AddClipboardFormatListener(host_)) {
      if (error) *error = i18n::T(i18n::S::kSystemServicesCannotMonitorClipboard);
      return false;
    }
  } else {
    RemoveClipboardFormatListener(host_);
  }
  enabled_ = enabled;
  ++generation_;
  return true;
}

bool ClipboardService::HandleMessage(UINT message) {
  if (message != WM_CLIPBOARDUPDATE) return false;
  if (!enabled_) return true;
  Capture();
  return true;
}

void ClipboardService::Capture() {
  if (!host_ || !OpenClipboard(host_)) return;
  std::string text;
  if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
    if (const auto* wide = static_cast<const wchar_t*>(GlobalLock(data))) {
      text = Utf16ToUtf8(std::wstring(wide));
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
  text = Trim(text);
  if (text.empty()) return;
  if (text.size() > 64 * 1024) text.resize(64 * 1024);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!items_.empty() && items_.front() == text) return;
    items_.erase(std::remove(items_.begin(), items_.end(), text), items_.end());
    items_.insert(items_.begin(), text);
    if (items_.size() > 20) items_.resize(20);
    ++generation_;
  }
  if (callback_) callback_();
}

void ClipboardService::Clear() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    items_.clear();
    ++generation_;
  }
  if (callback_) callback_();
}

void ClipboardService::CopyToClipboard(size_t index) {
  std::string text;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (index >= items_.size()) return;
    text = items_[index];
  }
  if (!host_ || !OpenClipboard(host_)) return;
  EmptyClipboard();
  const std::wstring wide = ToWide(text);
  const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory) {
    if (void* destination = GlobalLock(memory)) {
      std::memcpy(destination, wide.c_str(), bytes);
      GlobalUnlock(memory);
      if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    } else {
      GlobalFree(memory);
    }
  }
  CloseClipboard();
}

std::shared_ptr<const ClipboardSnapshot> ClipboardService::Snapshot() const {
  auto snapshot = std::make_shared<ClipboardSnapshot>();
  std::lock_guard<std::mutex> lock(mutex_);
  snapshot->generation = generation_;
  snapshot->enabled = enabled_;
  snapshot->items = items_;
  return snapshot;
}

// ---------------------------------------------------------------------------
// MediaService

struct MediaService::Impl {
  std::optional<winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager>
      manager;
  bool com_initialized = false;
  std::filesystem::path cache_dir;
  winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession current{nullptr};
  uint64_t track=0;
  std::string cover_key;
  std::string cover_path;
};

// 功能：把 SMTC 缩略图流写入缓存文件。扩展名按文件头选择，最大 8MB；返回绝对
// 路径，失败返回空。只在媒体 worker 调用，文件系统错误不外抛。
std::string SaveMediaCover(
    const winrt::Windows::Storage::Streams::IRandomAccessStreamReference& reference,
    const std::filesystem::path& cache_dir) {
  if (!reference || cache_dir.empty()) return {};
  try {
    const auto stream = reference.OpenReadAsync().get();
    const uint64_t size = stream.Size();
    if (size == 0 || size > 8ull * 1024ull * 1024ull) return {};
    winrt::Windows::Storage::Streams::DataReader reader(stream);
    reader.LoadAsync(static_cast<uint32_t>(size)).get();
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    reader.ReadBytes(bytes);
    if (bytes.size() < 12) return {};
    const char* extension = nullptr;
    if (bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
      extension = "png";
    } else if (bytes[0] == 0xFF && bytes[1] == 0xD8) {
      extension = "jpg";
    } else if (bytes[0] == 'B' && bytes[1] == 'M') {
      extension = "bmp";
    } else if (bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F') {
      extension = "gif";
    } else if (bytes[0] == 'R' && bytes[1] == 'I' && bytes[2] == 'F' && bytes[3] == 'F' &&
               bytes[8] == 'W' && bytes[9] == 'E' && bytes[10] == 'B' && bytes[11] == 'P') {
      extension = "webp";
    }
    if (!extension) return {};
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    if (ec) return {};
    const std::wstring name = L"media-cover-" + Utf8ToUtf16(RandomHex(12));
    const std::filesystem::path temporary = cache_dir / (name + L".tmp");
    const std::filesystem::path target = cache_dir / (name + L"." + Utf8ToUtf16(extension));
    {
      std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
      if (!output) return {};
      output.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
      if (!output) return {};
    }
    std::filesystem::rename(temporary, target, ec);
    if (ec) {
      std::filesystem::remove(temporary, ec);
      return {};
    }
    return Utf16ToUtf8(target.wstring());
  } catch (...) {
    return {};
  }
}

MediaService::MediaService() = default;

MediaService::~MediaService() { Stop(); }

bool MediaService::Start(Callback callback, std::string* error) {
  if (running_) return true;
  callback_ = std::move(callback);
  impl_ = std::make_unique<Impl>();
  stop_.store(false);
  running_ = true;
  thread_ = std::thread([this] { Run(); });
  if (!thread_.joinable()) {
    running_ = false;
    if (error) *error = i18n::T(i18n::S::kSystemServicesCannotStartMediaWorker);
    return false;
  }
  return true;
}

void MediaService::Stop() {
  if (!running_) return;
  stop_.store(true);
  if (thread_.joinable()) thread_.join();
  running_ = false;
  if (impl_ && !impl_->cover_path.empty()) {
    std::error_code ec;
    std::filesystem::remove(Utf8ToUtf16(impl_->cover_path), ec);
  }
  impl_.reset();
}

void MediaService::SetActive(bool active) {
  active_.store(active);
  if(!active) { std::lock_guard lock(mutex_); pending_.clear(); }
}

void MediaService::SetCacheDir(const std::filesystem::path& cache_dir) {
  if (impl_) impl_->cache_dir = cache_dir;
}

// 只接受当前已发布曲目的操作。连续拖动仅保留最新位置，普通命令按序执行。
void MediaService::Queue(int command,double fraction,uint64_t expected) {
  std::lock_guard lock(mutex_);
  if((expected && expected!=snapshot_->track) || !std::isfinite(fraction)) return;
  if(!active_.load() || !snapshot_->has_session || !snapshot_->track) return;
  if(command==4 && !pending_.empty() && pending_.back().command==4) pending_.pop_back();
  if(pending_.size()<16) pending_.push_back({command,snapshot_->track,fraction,++serial_});
}
void MediaService::TogglePlayPause() { Queue(1); }
void MediaService::Next() { Queue(2); }
void MediaService::Previous() { Queue(3); }
void MediaService::Seek(double fraction) {
  if(std::isfinite(fraction)) Queue(4,std::clamp(fraction,0.,1.));
}

std::shared_ptr<const MediaSnapshot> MediaService::Snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_;
}

void MediaService::Run() {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    impl_->com_initialized = true;
  } catch (...) {
    // 无 WinRT 运行环境时保持空快照，由 UI 显示“没有媒体会话”。
  }
  while (!stop_.load()) {
    if (!active_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      continue;
    }
    try {
      if (!impl_->manager.has_value()) {
        impl_->manager =
            winrt::Windows::Media::Control::
                GlobalSystemMediaTransportControlsSessionManager::RequestAsync()
                    .get();
      }
    } catch (...) {
      impl_->manager.reset();
    }
    std::vector<Action> actions;
    { std::lock_guard lock(mutex_); actions.swap(pending_); }
    for (const auto& item:actions) ExecuteCommand(item.command,item.track,item.position);
    PollOnce();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
  }
  if (impl_ && impl_->com_initialized) {
    impl_->current=nullptr;
    impl_->manager.reset();
    try {
      winrt::uninit_apartment();
    } catch (...) {
    }
  }
}

void MediaService::ExecuteCommand(int command,uint64_t track,double fraction) {
  if (!impl_ || !impl_->manager.has_value() || command == 0) return;
  try {
    const auto session = impl_->manager->GetCurrentSession();
    if (!session || session!=impl_->current || track!=impl_->track || !active_.load()) return;
    auto props=session.TryGetMediaPropertiesAsync().get();
    const auto identity=ToUtf8(props.Title().c_str())+"|"+ToUtf8(props.Artist().c_str())+"|"+
        ToUtf8(session.SourceAppUserModelId().c_str())+"|"+ToUtf8(props.AlbumTitle().c_str())+"|"+std::to_string(props.TrackNumber());
    if(identity!=impl_->cover_key || session!=impl_->manager->GetCurrentSession() || !active_.load()) return;
    if(command==4) {
      if(!session.GetPlaybackInfo().Controls().IsPlaybackPositionEnabled()) return;
      const auto timeline=session.GetTimelineProperties();
      const int64_t start=timeline.StartTime().count(),end=timeline.EndTime().count();
      if(end>start) session.TryChangePlaybackPositionAsync(start+static_cast<int64_t>((end-start)*fraction)).get();
    } else if (command == 1) {
      const auto info = session.GetPlaybackInfo();
      const auto controls = info.Controls();
      if (controls.IsPlayPauseToggleEnabled()) {
        session.TryTogglePlayPauseAsync().get();
      } else if (info.PlaybackStatus() == winrt::Windows::Media::Control::
          GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
        if (controls.IsPauseEnabled()) session.TryPauseAsync().get();
      } else if (controls.IsPlayEnabled()) {
        session.TryPlayAsync().get();
      }
    } else if (command == 2 && session.GetPlaybackInfo().Controls().IsNextEnabled()) {
      session.TrySkipNextAsync().get();
    } else if (command == 3 && session.GetPlaybackInfo().Controls().IsPreviousEnabled()) {
      session.TrySkipPreviousAsync().get();
    }
  } catch (...) {
  }
}

void MediaService::PollOnce() {
  auto snapshot = std::make_shared<MediaSnapshot>();
  try {
    if (!impl_ || !impl_->manager.has_value()) {
      snapshot->error = i18n::T(i18n::S::kSystemServicesMediaSessionUnavailable);
    } else {
      const auto session = impl_->manager->GetCurrentSession();
      if (!session || session!=impl_->current) {
        impl_->current=session;
        impl_->cover_key.clear();
      }
      if (session) {
        snapshot->has_session = true;
        const auto properties = session.TryGetMediaPropertiesAsync().get();
        snapshot->title = ToUtf8(properties.Title().c_str());
        snapshot->artist = ToUtf8(properties.Artist().c_str());
        snapshot->source_app = ToUtf8(session.SourceAppUserModelId().c_str());
        if (impl_) {
          const std::string cover_key =
              snapshot->title + "|" + snapshot->artist + "|" + snapshot->source_app + "|" +
              ToUtf8(properties.AlbumTitle().c_str()) + "|" + std::to_string(properties.TrackNumber());
          if (cover_key != impl_->cover_key) {
            ++impl_->track;
            impl_->cover_key = cover_key;
            if (!impl_->cover_path.empty()) {
              std::error_code ec;
              std::filesystem::remove(Utf8ToUtf16(impl_->cover_path), ec);
              impl_->cover_path.clear();
            }
            try {
              if (properties.Thumbnail()) {
                impl_->cover_path = SaveMediaCover(properties.Thumbnail(), impl_->cache_dir);
              }
            } catch (...) {
            }
          }
          snapshot->track=impl_->track;
          snapshot->cover_path = impl_->cover_path;
        }
        const auto info = session.GetPlaybackInfo();
        snapshot->playing =
            info.PlaybackStatus() == winrt::Windows::Media::Control::
                                         GlobalSystemMediaTransportControlsSessionPlaybackStatus::
                                             Playing;
        const auto controls = info.Controls();
        snapshot->can_play_pause = controls.IsPlayPauseToggleEnabled() ||
            (snapshot->playing ? controls.IsPauseEnabled() : controls.IsPlayEnabled());
        snapshot->can_seek = controls.IsPlaybackPositionEnabled();
        snapshot->can_next = controls.IsNextEnabled();
        snapshot->can_previous = controls.IsPreviousEnabled();
        const auto timeline = session.GetTimelineProperties();
        snapshot->position_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(timeline.Position()-timeline.StartTime()).count();
        if (impl_->manager->GetCurrentSession() != session) return;
        snapshot->duration_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(timeline.EndTime() -
                                                                  timeline.StartTime())
                .count();
        snapshot->can_seek &= snapshot->duration_ms>0;
        const auto confirmed=session.TryGetMediaPropertiesAsync().get();
        if(confirmed.Title()!=properties.Title() || confirmed.Artist()!=properties.Artist() ||
           confirmed.TrackNumber()!=properties.TrackNumber() || confirmed.AlbumTitle()!=properties.AlbumTitle() ||
           session!=impl_->manager->GetCurrentSession()) return;
      }
    }
  } catch (...) {
    *snapshot=MediaSnapshot{};
    snapshot->error = i18n::T(i18n::S::kSystemServicesMediaSessionUnavailable);
  }
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const MediaSnapshot& old = *snapshot_;
    changed = old.track!=snapshot->track || old.has_session != snapshot->has_session || old.playing != snapshot->playing ||
              old.title != snapshot->title || old.artist != snapshot->artist ||
              old.source_app != snapshot->source_app || old.cover_path != snapshot->cover_path ||
              old.error != snapshot->error ||
              old.can_play_pause != snapshot->can_play_pause ||
              old.can_seek != snapshot->can_seek || old.can_next != snapshot->can_next ||
              old.can_previous != snapshot->can_previous ||
              std::abs(old.position_ms - snapshot->position_ms) > 900 ||
              old.duration_ms != snapshot->duration_ms;
    if (changed) {
      snapshot->generation = old.generation + 1;
      snapshot_ = snapshot;
    }
  }
  if (changed && callback_) callback_();
}

}  // namespace dw::system
