#include "tcp_socket.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
namespace yuan::net::tcp {
namespace { void err(std::string *e,const char *m){if(e)*e=m;} int n(Socket s){return static_cast<int>(s);} }
bool initialize(std::string *e){
#ifdef _WIN32
 WSADATA d{}; if(WSAStartup(MAKEWORD(2,2),&d)!=0){err(e,"WSAStartup failed");return false;}
#else
 (void)e;
#endif
 return true;
}
void shutdown() noexcept {
#ifdef _WIN32
 WSACleanup();
#endif
}
void close(Socket s) noexcept { if(s==invalid_socket)return;
#ifdef _WIN32
 closesocket(static_cast<SOCKET>(s));
#else
 ::close(n(s));
#endif
}
void shutdown_read(Socket s) noexcept { if(s==invalid_socket)return; ::shutdown(n(s), 0); }
void shutdown_write(Socket s) noexcept { if(s==invalid_socket)return; ::shutdown(n(s), 1); }
Socket connect(const std::string &host,uint16_t port,std::string *e){addrinfo h{};h.ai_family=AF_UNSPEC;h.ai_socktype=SOCK_STREAM;addrinfo*r=nullptr;if(getaddrinfo(host.c_str(),std::to_string(port).c_str(),&h,&r)!=0){err(e,"getaddrinfo failed");return invalid_socket;}Socket out=invalid_socket;for(auto*i=r;i;i=i->ai_next){Socket s=static_cast<Socket>(::socket(i->ai_family,i->ai_socktype,i->ai_protocol));if(s==invalid_socket)continue;if(::connect(n(s),i->ai_addr,static_cast<int>(i->ai_addrlen))==0){out=s;break;}close(s);}freeaddrinfo(r);if(out==invalid_socket)err(e,"connect failed");return out;}
Socket listen(const std::string &host,uint16_t port,std::string *e){addrinfo h{};h.ai_family=AF_UNSPEC;h.ai_socktype=SOCK_STREAM;h.ai_flags=AI_PASSIVE;addrinfo*r=nullptr;if(getaddrinfo(host.empty()?nullptr:host.c_str(),std::to_string(port).c_str(),&h,&r)!=0){err(e,"getaddrinfo failed");return invalid_socket;}Socket out=invalid_socket;for(auto*i=r;i;i=i->ai_next){Socket s=static_cast<Socket>(::socket(i->ai_family,i->ai_socktype,i->ai_protocol));if(s==invalid_socket)continue;int y=1;setsockopt(n(s),SOL_SOCKET,SO_REUSEADDR,reinterpret_cast<const char*>(&y),sizeof(y));if(::bind(n(s),i->ai_addr,static_cast<int>(i->ai_addrlen))==0&&::listen(n(s),32)==0){out=s;break;}close(s);}freeaddrinfo(r);if(out==invalid_socket)err(e,"listen failed");return out;}
Socket accept(Socket s){sockaddr_storage a{};
#ifdef _WIN32
 int l=sizeof(a);
#else
 socklen_t l=sizeof(a);
#endif
 return static_cast<Socket>(::accept(n(s),reinterpret_cast<sockaddr*>(&a),&l));}
uint16_t local_port(Socket s){sockaddr_storage a{};
#ifdef _WIN32
 int l=sizeof(a);
#else
 socklen_t l=sizeof(a);
#endif
 if(getsockname(n(s),reinterpret_cast<sockaddr*>(&a),&l)!=0)return 0;if(a.ss_family==AF_INET)return ntohs(reinterpret_cast<sockaddr_in*>(&a)->sin_port);return ntohs(reinterpret_cast<sockaddr_in6*>(&a)->sin6_port);}
bool read_exact(Socket s,uint8_t*d,std::size_t z){while(z){int x=static_cast<int>(recv(n(s),reinterpret_cast<char*>(d),static_cast<int>(z),0));if(x<=0)return false;d+=x;z-=static_cast<std::size_t>(x);}return true;}
bool write_all(Socket s,const uint8_t*d,std::size_t z){while(z){int x=static_cast<int>(send(n(s),reinterpret_cast<const char*>(d),static_cast<int>(z),0));if(x<=0)return false;d+=x;z-=static_cast<std::size_t>(x);}return true;}
}
