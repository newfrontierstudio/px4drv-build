// driver_host.cpp

#define msg_prefix	"DriverHost_PX4"

#include "driver_host.hpp"

#include <aclapi.h>
#include <shlwapi.h>

#include "security_attributes.hpp"
#include "notify_icon.hpp"
#include "msg.h"

#pragma comment(lib, "shlwapi.lib")

namespace px4 {

DriverHost::DriverHost()
	: mutex_(nullptr),
	startup_event_(nullptr)
{
	configs_.Load(px4::util::path::GetFileBase() + L".ini");

	dev_defs_.Load(configs_);
}

DriverHost::~DriverHost()
{
	card_server_.reset();
	stream_server_.reset();
	ctrl_server_.reset();
	device_manager_.reset();

	if (startup_event_)
		CloseHandle(startup_event_);

	if (mutex_) {
		ReleaseMutex(mutex_);
		CloseHandle(mutex_);
	}
}

void DriverHost::Run()
{
	// ini の [DriverHost] LogFile が指定された場合だけ、msg をファイル出力に切り替える
	if (configs_.Exists(L"DriverHost")) {
		const std::wstring log_file = configs_.Get(L"DriverHost").Get(L"LogFile", L"");

		if (!log_file.empty()) {
			std::wstring log_path = log_file;

			if (PathIsRelativeW(log_path.c_str())) {
				WCHAR path[MAX_PATH];

				if (PathCanonicalizeW(path, (px4::util::path::GetDir() + log_path).c_str()))
					log_path = path;
			}

			msg_set_mode(MSG_MODE_LOG_FILE);
			msg_open_file(log_path.c_str());
		}
	}

	{
		SecurityAttributes sa(MUTEX_ALL_ACCESS);
		mutex_ = CreateMutexW(sa.Get(), TRUE, L"Global\\DriverHost_PX4_Mutex");
	}

	if (!mutex_)
		throw DriverHostError("px4::DriverHost::Run: CreateMutexW() failed.");

	if (GetLastError() == ERROR_ALREADY_EXISTS) {
		CloseHandle(mutex_);
		mutex_ = nullptr;
		return;
	}

	{
		SecurityAttributes sa(EVENT_ALL_ACCESS);
		startup_event_ = CreateEventW(sa.Get(), TRUE, FALSE, L"Global\\DriverHost_PX4_StartupEvent");
	}

	if (!startup_event_) {
		CloseHandle(mutex_);
		throw DriverHostError("px4::DriverHost::Run: CreateEventW() failed.");
	}

	device_manager_.reset(new px4::DeviceManager(dev_defs_, receiver_manager_));

	ctrl_server_.reset(new px4::CtrlServer(receiver_manager_));
	stream_server_.reset(new px4::StreamServer(receiver_manager_));
	card_server_.reset(new px4::CardServer(*device_manager_, receiver_manager_));

	if (!ctrl_server_->Start())
		throw DriverHostError("px4::DriverHost::Run: CtrlServer::Start() failed.");
	if (!stream_server_->Start())
		throw DriverHostError("px4::DriverHost::Run: StreamServer::Start() failed.");
	/* カード用パイプだけの障害で既存の TS 受信を停止させない */
	if (!card_server_->Start())
		msg_err("CardServer::Start() failed.\n");

	SetEvent(startup_event_);

	msg_info("Started\n");

	{
		NotifyIcon ni(L"ICON1", L"PX4 Device Driver");
		int n = 0;

		while (n < 3) {
			Sleep(5000);
			if (!ctrl_server_->GetActiveConnectionCount() &&
				!stream_server_->GetActiveConnectionCount() &&
				!card_server_->GetActiveConnectionCount())
				n++;
			else
				n = 0;
		}
	}

	msg_info("No active connections, exiting\n");

	card_server_.reset();
	stream_server_.reset();
	ctrl_server_.reset();
	device_manager_.reset();

	CloseHandle(startup_event_);
	startup_event_ = nullptr;

	ReleaseMutex(mutex_);
	CloseHandle(mutex_);
	mutex_ = nullptr;
}

} // namespace px4
