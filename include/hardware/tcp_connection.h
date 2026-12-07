#pragma once

/**
 * Looks into and resets the TCP connection behind a socket, which the socket API of this SDK
 * cannot do. Call these from any task except lwIP's own.
 */

/** Bytes queued on the connection that the peer has not acknowledged, or -1 if it is gone. */
int tcpUnackedBytes(int fd);

/**
 * Reset the connection and free its unsent data now. close() alone keeps that data (up to the
 * 5.7 KB send buffer) while lwIP retries a peer that stopped reading or vanished, which fragments
 * the heap until TLS cannot allocate. SO_LINGER, the usual way to ask for a reset, is compiled out
 * of this SDK.
 *
 * The socket stays open and must still be closed. Does nothing if the connection is already gone.
 */
void tcpAbortConnection(int fd);
