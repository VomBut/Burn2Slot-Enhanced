#pragma once
#include "diagnostics.h"
namespace b2se {
struct Receipt {
    std::string name;
    const char* stage="idle";
    int error=0,firstError=0;
    unsigned attempts=0;
    uint32_t bytes=0,crc=0;
};
using StoreFn=bool(*)(const char*,const std::string&,const char**,int*);
bool storeTxt(const char*,const std::string&,const char**,int*);
bool writeNumbered(const std::string& dir,const std::string& body,Receipt& out,StoreFn store=storeTxt,const SessionTrace* prior=nullptr);
bool writeSuiteReport(const std::string& dir,const std::string& body,Receipt& out);
bool reviewSuite(const std::string& dir,SessionTrace& trace,Progress cb=nullptr);
bool sdBatch(const std::string& dir,bool create,Receipt& out,unsigned& count,Progress cb=nullptr);
// Creates and immediately independently rechecks one batch. Does not touch
// the cartridge. The caller must not start a destructive suite on failure.
bool sdSessionCheck(const std::string& dir,SessionTrace& trace,Progress cb=nullptr);
}
