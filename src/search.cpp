#include "search.hpp"
#include "store.hpp"
#include <sqlite3.h>
#include <sstream>

namespace dementre {
namespace {
struct Statement {
    sqlite3_stmt* p=nullptr;
    ~Statement(){sqlite3_finalize(p);}
};
}
SearchIndex::SearchIndex(const Snapshot& data) {
    count=data.games.size()+data.discovered.size();
    if(!count||count>20000||!sqlite3_compileoption_used("ENABLE_FTS5"))return;
    sqlite3* memory=nullptr;
    const auto rc=sqlite3_open(":memory:",&memory);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> guard(memory,sqlite3_close);
    if(rc!=SQLITE_OK)return;
    const char* schema="PRAGMA temp_store=MEMORY;PRAGMA max_page_count=4096;"
        "CREATE VIRTUAL TABLE docs USING fts5(body,content='',tokenize='unicode61');BEGIN";
    if(sqlite3_exec(memory,schema,nullptr,nullptr,nullptr)!=SQLITE_OK)return;
    Statement add;
    if(sqlite3_prepare_v2(memory,"INSERT INTO docs(rowid,body) VALUES(?,?)",-1,&add.p,nullptr)!=SQLITE_OK)return;
    int position=0;
    auto put=[&](const std::string& s){
        sqlite3_reset(add.p);
        return sqlite3_bind_int(add.p,1,++position)==SQLITE_OK&&
            sqlite3_bind_text(add.p,2,s.data(),int(s.size()),SQLITE_TRANSIENT)==SQLITE_OK&&
            sqlite3_step(add.p)==SQLITE_DONE;
    };
    for(const auto& x:data.games)
        if(!put(x.id+" "+x.title+" "+x.category+" "+x.developer+" "+x.license+" "+x.version))return;
    for(const auto& x:data.discovered)
        if(!put(x.title+" "+x.original+" "+x.title_id+" "+x.content_id+" "+x.description+" "+x.developer+" "+
               x.category+" "+x.vr+" "+x.region+" "+x.source+" "+x.version+" "+x.license))return;
    if(sqlite3_exec(memory,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK)db=guard.release();
}
SearchIndex::~SearchIndex(){if(db)sqlite3_close(db);}
const std::vector<bool>& SearchIndex::matches(const std::string& query)const{
    if(query==last)return hits;
    last=query;hits.clear();
    if(!db||query.empty()||query.size()>128)return hits;
    // Treat input as words. Quotes, operators and wildcard characters never
    // become executable FTS syntax. Bind even the escaped expression.
    std::istringstream input(query);
    std::string word,expr;
    while(input>>word){
        if(!expr.empty())expr+=" AND ";
        expr+='"';
        for(char c:word){if(c=='"')expr+='"';expr+=c;}
        expr+="\"*";
    }
    Statement select;
    if(expr.empty()||sqlite3_prepare_v2(db,"SELECT rowid FROM docs WHERE docs MATCH ?",-1,&select.p,nullptr)!=SQLITE_OK||
       sqlite3_bind_text(select.p,1,expr.c_str(),-1,SQLITE_TRANSIENT)!=SQLITE_OK)return hits;
    hits.resize(count);
    int rc;
    while((rc=sqlite3_step(select.p))==SQLITE_ROW){
        auto row=sqlite3_column_int64(select.p,0);
        if(row>0&&static_cast<size_t>(row)<=count)hits[row-1]=true;
    }
    if(rc!=SQLITE_DONE)hits.clear();
    return hits;
}
}
