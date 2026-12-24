#pragma once
#include <string>
namespace GL {
inline std::string ServerStartCode(const std::string& ip) {
    std::string s = R"JS(const game=process.ppid;setInterval(()=>{try{process.kill(game,0)}catch(e){if(e.code==='ESRCH')process.exit(0)}},1000).unref();
const h=require('http'),c=h.createServer;
h.createServer=(...a)=>{
 const s=c(...a),listen=s.listen.bind(s);s.keepAliveTimeout=0;
 s.listen=(p,...args)=>{
  if('@IP'==='127.0.0.1'){const six=c(...a);six.keepAliveTimeout=0;six.on('error',()=>{});six.listen({port:p,host:'::1',ipv6Only:true});}
  return listen(p,'@IP',...args)};
 return s};
require('./serb.js'))JS";
    for (size_t i; (i = s.find("@IP")) != s.npos;) s.replace(i, 3, ip);
    for (char& ch : s) if (ch == '\r' || ch == '\n') ch = ' ';
    return s;
}
}
