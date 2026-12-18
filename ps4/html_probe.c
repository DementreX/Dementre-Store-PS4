/* Synthetic HTML fixture: no network or external files. */
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>
#include <libxml/uri.h>
#include <string.h>
int main(void) {
    const char* text="<html><head><title>Fixture</title></head><body>Homebrew</body></html>";
    htmlDocPtr doc=htmlReadMemory(text,(int)strlen(text),"https://example.invalid/",NULL,HTML_PARSE_NONET);
    if(!doc) return 1;
    xmlChar* uri=xmlBuildURI(BAD_CAST "cover.png",BAD_CAST "https://example.invalid/catalog/");
    int ok=uri&&xmlStrEqual(uri,BAD_CAST "https://example.invalid/catalog/cover.png")&&xmlDocGetRootElement(doc);
    xmlFree(uri);
    xmlFreeDoc(doc);
    return ok?0:2;
}
