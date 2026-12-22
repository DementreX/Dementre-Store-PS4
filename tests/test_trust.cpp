#include "trust.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace dementre::platform;
void check(bool value){if(!value)throw std::runtime_error("trust store regression");}
int main(int argc,char** argv){
    for(auto invalid:{std::string{},std::string("not a PEM"),std::string("-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----"),std::string(tls::maxBundle+1,'x')}){
        bool failed=false;
        try{tls::checkCertificates(invalid);}catch(const std::runtime_error&){failed=true;}
        check(failed);
    }
    if(argc==2){
        std::vector<std::string> steps;
        Checkpoint trace=[&](const char* name){steps.emplace_back(name);};
        auto bytes=tls::readBundle(argv[1],trace);
        check(tls::checkCertificates(bytes)==tls::rootCount);
        for(auto bad:{bytes+"-----BEGIN PRIVATE KEY-----",bytes.substr(0,bytes.rfind("-----END"))}){
            bool rejected=false;
            try{tls::checkCertificates(bad);}catch(const std::runtime_error&){rejected=true;}
            check(rejected);
        }
        check(steps==std::vector<std::string>{"ca_read","ca_digest"});
        std::cout<<"145 bundled roots loaded from memory\n";
    }
}
