// Diagnostic for target SQLite and JSON libraries. No application data is modified.
#include <sqlite3.h>
#include <json-c/json.h>
#include <cstdio>
int main() {
 sqlite3* db=nullptr;
 int rc=sqlite3_open(":memory:",&db);
 if(rc!=SQLITE_OK){if(db)sqlite3_close(db);return 1;}
 rc=sqlite3_exec(db,"CREATE TABLE games(id TEXT PRIMARY KEY); INSERT INTO games VALUES('demo');",nullptr,nullptr,nullptr);
 sqlite3_close(db);
 if(rc!=SQLITE_OK)return 2;
 json_object* obj=json_tokener_parse("{\"schema\":1}");
 json_object* schema=nullptr;
 bool valid=obj&&json_object_object_get_ex(obj,"schema",&schema)&&json_object_get_int(schema)==1;
 if(obj)json_object_put(obj);
 if(!valid)return 3;
 std::printf("SQLite and JSON diagnostic passed\n");
 return 0;
}
