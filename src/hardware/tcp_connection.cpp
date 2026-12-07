#include "hardware/tcp_connection.h"

#include <lwip/priv/tcp_priv.h>
#include <lwip/priv/tcpip_priv.h>
#include <lwip/sockets.h>
#include <lwip/tcp.h>

namespace {

struct PcbCall {
  tcpip_api_call_data base;  // must be first: lwIP hands the callback a pointer to it
  uint32_t remote_addr;
  uint16_t remote_port;
  uint16_t local_port;
  int unacked;  // result of readUnacked; stays -1 when no connection matches
};

/** Runs on the lwIP task, the only place its connection list may be walked or changed. */
tcp_pcb* findPcb(const PcbCall& call) {
  for (tcp_pcb* pcb = tcp_active_pcbs; pcb != nullptr; pcb = pcb->next) {
    if (pcb->local_port == call.local_port && pcb->remote_port == call.remote_port &&
        IP_IS_V4(&pcb->remote_ip) && ip_2_ip4(&pcb->remote_ip)->addr == call.remote_addr) {
      return pcb;
    }
  }
  return nullptr;
}

err_t readUnacked(tcpip_api_call_data* data) {
  PcbCall* call = reinterpret_cast<PcbCall*>(data);
  const tcp_pcb* pcb = findPcb(*call);
  if (pcb != nullptr) {
    // Next sequence number to be queued minus the highest one acknowledged.
    call->unacked = static_cast<int>(pcb->snd_lbb - pcb->lastack);
  }
  return ERR_OK;
}

err_t abortPcb(tcpip_api_call_data* data) {
  tcp_pcb* pcb = findPcb(*reinterpret_cast<PcbCall*>(data));
  if (pcb != nullptr) {
    tcp_abort(pcb);  // frees pcb and tells the socket; nothing may touch pcb after this
  }
  return ERR_OK;
}

/** Fills in the socket's addresses and runs fn on the lwIP task. False if fd is not connected. */
bool callOnPcb(int fd, tcpip_api_call_fn fn, PcbCall& call) {
  sockaddr_in remote{};
  sockaddr_in local{};
  socklen_t remote_len = sizeof(remote);
  socklen_t local_len = sizeof(local);
  if (getpeername(fd, reinterpret_cast<sockaddr*>(&remote), &remote_len) != 0 ||
      getsockname(fd, reinterpret_cast<sockaddr*>(&local), &local_len) != 0 ||
      remote.sin_family != AF_INET) {
    return false;
  }
  call.remote_addr = remote.sin_addr.s_addr;
  call.remote_port = ntohs(remote.sin_port);
  call.local_port = ntohs(local.sin_port);
  return tcpip_api_call(fn, &call.base) == ERR_OK;
}

}  // namespace

int tcpUnackedBytes(int fd) {
  PcbCall call{};
  call.unacked = -1;
  return callOnPcb(fd, readUnacked, call) ? call.unacked : -1;
}

void tcpAbortConnection(int fd) {
  PcbCall call{};
  callOnPcb(fd, abortPcb, call);
}
