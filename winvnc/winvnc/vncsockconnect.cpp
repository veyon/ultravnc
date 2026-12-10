// This file is part of UltraVNC
// https://github.com/ultravnc/UltraVNC
// https://uvnc.com/
//
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SPDX-FileCopyrightText: Copyright (C) 2002-2025 UltraVNC Team Members. All Rights Reserved.
// SPDX-FileCopyrightText: Copyright (C) 1999-2002 Vdacc-VNC & eSVNC Projects. All Rights Reserved.
// SPDX-FileCopyrightText: Copyright (C) 1999 AT&T Laboratories Cambridge. All Rights Reserved.
//


// vncSockConnect.cpp

// Implementation of the listening socket class

#include "stdhdrs.h"
#include "vsocket.h"
#include "vncsockconnect.h"
#include "vncserver.h"
#include <omnithread.h>
#include "SettingsManager.h"
#include "UdpEchoServer.h"


#ifdef HTTP_SUPPORT
VBool maybeHandleHTTPRequest(VSocket* sock,vncServer* svr);
bool vncHTTPClaimBridgedPeer(VSocket* sock);
#endif

// The function for the spawned thread to run
class vncSockConnectThread : public omni_thread
{
public:
	// Init routine
	virtual BOOL Init(VSocket *socket, vncServer *server);

	// Code to be executed by the thread
	virtual void *run_undetached(void * arg);

	// Fields used internally
	BOOL		m_shutdown;
	// set by the thread right before it terminates
	volatile BOOL	m_finished;
protected:
	VSocket		*m_socket;
	vncServer	*m_server;
};

// Method implementations
BOOL vncSockConnectThread::Init(VSocket *socket, vncServer *server)
{
	// Save the server pointer
	m_server = server;

	// Save the socket pointer
	m_socket = socket;

	// Start the thread
	m_shutdown = FALSE;
	m_finished = FALSE;
	start_undetached();

	return TRUE;
}

// Code to be executed by the thread
void *vncSockConnectThread::run_undetached(void * arg)
{
	// Go into a loop, listening for connections on the given socket
	VSocket* new_socket = NULL;
	while (!m_shutdown && !fShutdownOrdered)
	{
		// Accept an incoming connection
		new_socket = m_socket->Accept();
		if (new_socket == NULL)
			break;
		else
		{
#ifdef HTTP_SUPPORT
			// A WebSocket bridge connection from the HTTP server: report the browser's
			// real address so it is filtered and authenticated as a remote client.
			bool bridged = vncHTTPClaimBridgedPeer(new_socket);
			if(!bridged && settings->getHttpPortNumber()== settings->getPortNumber())
			{
				if (maybeHandleHTTPRequest(new_socket,m_server)) {
 					// HTTP request has been handled and new_socket closed. The client will
 					// now reconnect to the RFB port and we will carry on.
 					vnclog.Print(LL_CLIENTS,VNCLOG("Woo hoo! Served Java applet via RFB!"));
 					continue;
 				}
			}
#endif

			vnclog.Print(LL_LOGSCREEN, "connection from %s", new_socket->GetPeerName(true));
			vnclog.Print(LL_CLIENTS, VNCLOG("accepted connection from %s\n"), new_socket->GetPeerName(true));
			if (!m_shutdown && !fShutdownOrdered)
			{
				// the server (i.e. the new client or AddClient() itself on failure) owns and deletes
				// the socket from now on, so never touch it here again - otherwise it gets deleted
				// twice if the shutdown is requested while or after the client has been added
				m_server->AddClient(new_socket, FALSE, FALSE,NULL,false);
				new_socket = NULL;
			}
		}

		if (m_shutdown || fShutdownOrdered) 
		{
			break;
		}
		
	}
	if (new_socket)
		delete new_socket;

	vnclog.Print(LL_STATE, VNCLOG("quitting socket connection thread\n"));

	m_finished = TRUE;

	return NULL;
}

// The vncSockConnect class implementation

vncSockConnect::vncSockConnect()
{
	m_thread = NULL;
}

vncSockConnect::~vncSockConnect()
{
    m_socket.Shutdown();
	m_socket.Close();

    // Join with our lovely thread
    if (m_thread != NULL)
    {
	// *** This is a hack to force the listen thread out of the accept call,
	// because Winsock accept semantics are broken
	((vncSockConnectThread *)m_thread)->m_shutdown = TRUE;

	// On current Windows versions closing the listening socket makes accept() return immediately,
	// so give the thread a chance to quit before applying the hack: as nothing is listening any
	// longer, the connection attempt below blocks for about 2 seconds until it fails.
	for (int i = 0; i < 50 && !((vncSockConnectThread *)m_thread)->m_finished; i++)
		Sleep(10);

	if (!((vncSockConnectThread *)m_thread)->m_finished)
	{
		VSocket socket;
		if (settings->getIPV6()) {
			socket.CreateBindConnect("localhost", m_port);
		}
		else {
			socket.Create();
			socket.Bind(0);
			socket.Connect("localhost", m_port);
		}
		socket.Close();
	}

	void *returnval;
	m_thread->join(&returnval);
	m_thread = NULL;

	m_socket.Close();
    }
}

BOOL vncSockConnect::Init(vncServer *server, UINT port)
{
	// Save the port id
	m_port = port;

	if (settings->getIPV6()) {
		if (!m_socket.CreateBindListen(m_port, settings->getLoopbackOnly()))
			return FALSE;
	}
	else {
		// Create the listening socket
		if (!m_socket.Create())
			return FALSE;

		// Bind it
		if (!m_socket.Bind(m_port, settings->getLoopbackOnly()))
			return FALSE;

		// Set it to listen
		if (!m_socket.Listen())
			return FALSE;
	}
#ifndef ULTRAVNC_VEYON_SUPPORT
	//udpecho server
	StartEchoServer(m_port);
#endif
	// Create the new thread
	m_thread = new vncSockConnectThread;
	if (m_thread == NULL)
		return FALSE;

	// And start it running
	return ((vncSockConnectThread *)m_thread)->Init(&m_socket, server);
}

