#pragma once
#include "ui/SshClient.h"
namespace bothy::fw::sshworker{
bool start(ssh::Config&,const char* iface);
void stop();
bool send(const std::string&);
ssh::Snapshot snapshot();
bool active();
}
