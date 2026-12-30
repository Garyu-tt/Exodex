#include "protocol.hpp"
#include <iostream>
int main() {
    const auto s=exodex::parse("EXODEX-NATIVE-1\r\ndisk\t726f6f74\t\t69646c65\nmessage\t61\te4bda0090a\t70656e64696e67\t\t6d657373616765\ncommand\t62\t70696e67\t6f6b\t706f6e67\nability\t63\t6c6f776572\t\n");
    if(s.root!="root" || s.messages.size()!=1 || s.messages[0].text!="\xe4\xbd\xa0\t\n" ||
       s.commands[0].detail!="pong" || s.abilities[0].ops!="lower") return 1;
    try { exodex::parse("EXODEX-NATIVE-1\ndisk\tX\t\t\n"); return 2; } catch(const std::runtime_error&) {}
    try { exodex::command("shell"); return 3; } catch(const std::runtime_error&) {}
    try { exodex::command("codex","../a"); return 4; } catch(const std::runtime_error&) {}
    if(exodex::command("codex","abc")!="EXODEX-COMMAND-1\ncodex\tabc\n\n") return 5;
    std::cout<<"native protocol PASS\n";
}
