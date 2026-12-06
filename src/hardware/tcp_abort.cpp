#include "hardware/tcp_abort.h"

#include <lwip/priv/tcp_priv.h>
#include <lwip/priv/tcpip_priv.h>
#include <lwip/sockets.h>
#include <lwip/tcp.h>

namespace {

struct AbortCall {
  tcpip_api_call_data base;  // must be first: lwIP hands the callback a pointer to it
  uint32_t remote_addr;
  uint16_t remote_port;
  uint16_t local_port;
};

/** Runs on the lwIP task, the only place its connection list may be walked or changed. */
err_t abortMatching(tcpip_api_call_data* data) {
  const AbortCall* call = reinterpret_cast<const AbortCall*>(data);
  for (tcp_pcb* pcb = tcp_active_pcbs; pcb != nullptr; pcb = pcb->next) {
    if (pcb->local_port == call->local_port && pcb->remote_port == call->remote_port &&
        IP_IS_V4(&pcb->remote_ip) && ip_2_ip4(&pcb->remote_ip)->addr == call->remote_addr) {
      tcp_abort(pcb);  // frees pcb and tells the socket; nothing may touch pcb after this
      break;
    }
  }
  return ERR_OK;
}

}  // namespace

void tcpAbortConnection(int fd) {
  sockaddr_in remote{};
  sockaddr_in local{};
  socklen_t remote_len = sizeof(remote);
  socklen_t local_len = sizeof(local);
  if (getpeername(fd, reinterpret_cast<sockaddr*>(&remote), &remote_len) != 0 ||
      getsockname(fd, reinterpret_cast<sockaddr*>(&local), &local_len) != 0 ||
      remote.sin_family != AF_INET) {
    return;
  }
  AbortCall call{};
  call.remote_addr = remote.sin_addr.s_addr;
  call.remote_port = ntohs(remote.sin_port);
  call.local_port = ntohs(local.sin_port);
  tcpip_api_call(abortMatching, &call.base);
}
