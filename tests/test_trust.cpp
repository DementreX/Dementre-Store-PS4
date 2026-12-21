#include "trust.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace dementre::platform;
void check(bool value){if(!value)throw std::runtime_error("trust store regression");}
int main(int argc,char** argv){
    for(auto invalid:{std::string{},std::string("not a PEM"),std::string(tls::maxBundle+1,'x')}){
        bool failed=false;
        try{tls::checkCertificates(invalid);}catch(const std::runtime_error&){failed=true;}
        check(failed);
    }
    if(argc==2){
        std::vector<std::string> steps;
        Checkpoint trace=[&](const char* name){steps.emplace_back(name);};
        auto bytes=tls::readBundle(argv[1],trace);
        check(tls::checkCertificates(bytes,trace)==145);
        check(steps==std::vector<std::string>{"ca_read","ca_digest","ca_parse","ca_store","ca_free"});
        std::cout<<"145 bundled roots loaded from memory\n";
    }
}
