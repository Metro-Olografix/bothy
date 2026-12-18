import ctypes as C,socket,subprocess,sys,threading,os,time
from pathlib import Path
L=C.CDLL("libssh.so.4")
def func(name,args,ret=C.c_int):
 f=getattr(L,name);f.argtypes=args;f.restype=ret;return f
P=C.c_void_p;I=C.c_int;S=C.c_char_p
new=func("ssh_new",[],P);bindnew=func("ssh_bind_new",[],P);opts=func("ssh_bind_options_set",[P,I,P]);accept=func("ssh_bind_accept_fd",[P,P,I]);kex=func("ssh_handle_key_exchange",[P]);get=func("ssh_message_get",[P],P);typ=func("ssh_message_type",[P]);sub=func("ssh_message_subtype",[P]);password=func("ssh_message_auth_password",[P],S);user=func("ssh_message_auth_user",[P],S);auth=func("ssh_message_auth_reply_success",[P,I]);opench=func("ssh_message_channel_request_open_reply_accept",[P],P);reply=func("ssh_message_channel_request_reply_success",[P]);default=func("ssh_message_reply_default",[P]);free=func("ssh_message_free",[P],None);write=func("ssh_channel_write",[P,P,C.c_uint32]);read=func("ssh_channel_read_timeout",[P,P,C.c_uint32,I,I]);disconnect=func("ssh_disconnect",[P],None);frees=func("ssh_free",[P],None);setauth=func("ssh_set_auth_methods",[P,I],None)
key=Path(__file__).with_name("hostkey");client=key.with_name("client");fp=subprocess.check_output(["ssh-keygen","-lf",str(key)+".pub","-E","sha256"],text=True).split()[1]
listener=socket.socket();listener.bind(("127.0.0.1",0));listener.listen();port=listener.getsockname()[1];listener.settimeout(20)
observed=[]
def serve():
 counts=observed
 for _ in range(2):
  sock,_=listener.accept();fd=sock.detach();b=bindnew();ss=new();path=C.create_string_buffer(os.fsencode(key))
  if opts(b,5,path)!=0:raise RuntimeError("key setup")
  if accept(b,ss,fd)!=0 or kex(ss)!=0:raise RuntimeError("handshake")
  setauth(ss,2);attempts=0;ch=None
  while True:
   m=get(ss)
   if not m:break
   t=typ(m);s=sub(m)
   if t==1:
    pwd=password(m);usr=user(m)
    if pwd is not None:attempts+=1
    if pwd==b"synthetic-test-password" and usr==b"bothy-test":auth(m,0)
    else:default(m)
   elif t==2:ch=opench(m)
   elif t==3 and ch:
    reply(m)
    if s==3: # SSH_CHANNEL_REQUEST_SHELL
     msg=b"bench-ready\n";write(ch,msg,len(msg));buf=C.create_string_buffer(256)
     n=read(ch,buf,256,0,5000);print("server channel read",n,repr(buf.raw[:max(n,0)]),flush=True)
     if n>0 and b"echo-test" in buf.raw[:n]:
      msg=b"bench-echo\n";write(ch,msg,len(msg));time.sleep(1.0)
     free(m);break
   else:default(m)
   free(m)
  counts.append(attempts);disconnect(ss);frees(ss)
 print("Password attempts by connection:",counts,flush=True)
 assert counts==[0,1],counts
thread=threading.Thread(target=serve,daemon=True);thread.start()
for pin,mode in [("SHA256:"+"A"*43,"reject"),(fp,"connect")]:
 p=subprocess.run([str(client),str(port),pin,mode],capture_output=True,text=True,timeout=22);print(p.stdout,p.stderr,flush=True);assert p.returncode==0,p.returncode
thread.join(10);assert not thread.is_alive();assert observed==[0,1],observed
