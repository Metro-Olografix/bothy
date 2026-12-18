#!/usr/bin/env python3
"""Real Python Reticulum TCP loopback and rrcd, with Bothy's actual Rust wire codec.
No physical modem or radio; all identities and configurations are temporary.
Run: python live.py /path/to/rrcd /path/to/libbothy_rrc_wire_test.so
"""
import ctypes as C
import os
import pathlib
import queue
import socket
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0,str(pathlib.Path(sys.argv[1]).resolve()))
import RNS
from rrcd.codec import decode
from rrcd.constants import *
from rrcd.config import HubRuntimeConfig
from rrcd.service import HubService

class Meta(C.Structure):
    _fields_=[("kind",C.c_uint64),("ts",C.c_uint64),("id",C.c_ubyte*8),
              ("source",C.c_ubyte*16),("destination",C.c_ubyte*16),("has_destination",C.c_ubyte)]
class Span(C.Structure):
    _fields_=[("offset",C.c_uint16),("length",C.c_uint16)]
class View(C.Structure):
    _fields_=[("meta",Meta),("room",Span),("nick",Span),("body",Span),("text",Span),("body_kind",C.c_ubyte)]
def write_config(path,port,server):
    path.mkdir()
    mode="TCPServerInterface" if server else "TCPClientInterface"
    opts=f"listen_ip = 127.0.0.1\n    listen_port = {port}" if server else f"target_host = 127.0.0.1\n    target_port = {port}"
    (path/"config").write_text(f"[reticulum]\n  enable_transport = False\n  share_instance = False\n[logging]\n  loglevel = 2\n[interfaces]\n  [[Loopback]]\n    type = {mode}\n    enabled = True\n    {opts}\n")
def server(root):
    root=pathlib.Path(root)
    ident=RNS.Identity()
    ident.to_file(str(root/"identity"))
    service=HubService(HubRuntimeConfig(configdir=str(root/"server"),identity_path=str(root/"identity"),
        hub_name="Bothy local test",announce_on_start=False,enable_resource_transfer=False))
    service.start()
    (root/"ready").write_text(service.destination.hash.hex())
    while True: time.sleep(1)
def wait_for(predicate,description,seconds=15):
    until=time.monotonic()+seconds
    while time.monotonic()<until:
        if predicate(): return
        time.sleep(.1)
    raise RuntimeError("timeout: "+description)
def client(root,library):
    RNS.Reticulum(configdir=str(root/"client"),require_shared_instance=False)
    ident=RNS.Identity()
    hub_hash=bytes.fromhex((root/"ready").read_text())
    RNS.Transport.request_path(hub_hash)
    wait_for(lambda:RNS.Transport.has_path(hub_hash),"hub path")
    hub=RNS.Identity.recall(hub_hash)
    assert hub
    dest=RNS.Destination(hub,RNS.Destination.OUT,RNS.Destination.SINGLE,*HUB_DEST_NAME.split("."))
    lib=C.CDLL(str(pathlib.Path(library).resolve()))
    lib.rs_handheld_rrc_encode.argtypes=[C.POINTER(Meta),C.c_char_p,C.c_size_t,C.c_char_p,C.c_size_t,C.c_char_p,C.c_size_t,C.c_ubyte,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
    lib.rs_handheld_rrc_decode.argtypes=[C.c_char_p,C.c_size_t,C.POINTER(View)]
    packets=queue.Queue()
    connected=threading.Event()
    def establish(link):
        link.set_packet_callback(lambda raw,_:packets.put(bytes(raw)))
        connected.set()
    link=RNS.Link(dest,established_callback=establish)
    assert connected.wait(15),"link not established"
    link.identify(ident)
    time.sleep(.3)
    def send(kind,room=b"",body=b"",body_kind=0,nick=b""):
        m=Meta(kind=kind,ts=int(time.time()*1000),id=(C.c_ubyte*8).from_buffer_copy(os.urandom(8)),source=(C.c_ubyte*16).from_buffer_copy(ident.hash))
        b=C.create_string_buffer(431); n=C.c_size_t()
        assert lib.rs_handheld_rrc_encode(C.byref(m),room,len(room),nick,len(nick),body,len(body),body_kind,b,len(b),C.byref(n))==0
        assert RNS.Packet(link,bytes(b.raw[:n.value])).send() is not None
    def receive(kind):
        end=time.monotonic()+15
        while time.monotonic()<end:
            raw=packets.get(timeout=max(.1,end-time.monotonic()))
            env=decode(raw)
            if env.get(K_T)==T_ERROR:
                raise RuntimeError("rrcd returned error: "+str(env.get(K_BODY)))
            v=View()
            assert lib.rs_handheld_rrc_decode(raw,len(raw),C.byref(v))==0,"Rust did not decode server packet"
            if v.meta.kind==kind:return env
        raise RuntimeError(f"timeout waiting for {kind}")
    send(T_HELLO,body=b"1.0",body_kind=3,nick=b"BothyTest")
    receive(T_WELCOME); print("PASS native HELLO/WELCOME through encrypted RNS link",flush=True)
    send(T_JOIN,b"#loopback")
    receive(T_JOINED); print("PASS JOIN/JOINED",flush=True)
    send(T_MSG,b"#loopback",b"hello from Bothy codec",1)
    env=receive(T_MSG)
    assert env[K_BODY]=="hello from Bothy codec"
    print("PASS room message and echo",flush=True)
    send(T_PART,b"#loopback")
    receive(T_PARTED); print("PASS PART/PARTED",flush=True)
    link.teardown()
if __name__=="__main__":
    if len(sys.argv)>3 and sys.argv[3]=="--server":
        server(sys.argv[4])
    else:
        with tempfile.TemporaryDirectory(prefix="bothy-rrc-live-") as directory:
            root=pathlib.Path(directory)
            with socket.socket() as s:
                s.bind(("127.0.0.1",0)); port=s.getsockname()[1]
            write_config(root/"server",port,True); write_config(root/"client",port,False)
            proc=subprocess.Popen([sys.executable,__file__,sys.argv[1],sys.argv[2],"--server",directory])
            try:
                wait_for(lambda:(root/"ready").exists() or proc.poll() is not None,"rrcd startup")
                assert proc.poll() is None,"rrcd exited"
                client(root,sys.argv[2])
            finally:
                proc.terminate()
                try: proc.wait(timeout=5)
                except subprocess.TimeoutExpired: proc.kill();proc.wait()
