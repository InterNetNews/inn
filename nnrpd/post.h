/*
**  NetNews Reading Protocol server.
*/

typedef enum _HEADERTYPE {
    HTobs,
    HTreq,
    HTstd
} HEADERTYPE;

typedef struct _HEADER {
    const char *Name;
    bool CanSet;
    HEADERTYPE Type;
    int Size;
    char *Value; /* Just after ':' in header field. */
    char *Body;  /* Where actual body begins. */
    int Len;     /* Body length excluding trailing white spaces. */
} HEADER;

extern HEADER Table[];
extern HEADER *EndOfTable;
extern char **OtherHeaders;
extern size_t OtherCount;
extern size_t OtherSize;
extern void OtherHeaderEnsureCapacity(size_t count);

#define HDR(_x) (Table[(_x)].Body)

/* The body and value start together until whitespace is trimmed. */
static inline void
header_set(HEADER *header, char *value)
{
    header->Body = value;
    header->Value = value;
    header->Len = value == NULL ? 0 : strlen(value);
}

enum {
    HDR__PATH,
    HDR__FROM,
    HDR__NEWSGROUPS,
    HDR__SUBJECT,
    HDR__CONTROL,
    HDR__SUPERSEDES,
    HDR__FOLLOWUPTO,
    HDR__DATE,
    HDR__ORGANIZATION,
    HDR__LINES,
    HDR__SENDER,
    HDR__APPROVED,
    HDR__ARCHIVE,
    HDR__DISTRIBUTION,
    HDR__EXPIRES,
    HDR__MESSAGEID,
    HDR__REFERENCES,
    HDR__REPLY_TO,
    HDR__NNTP_POSTING_HOST,
    HDR__MIME_VERSION,
    HDR__CONTENT_TYPE,
    HDR__CONTENT_TRANSFER_ENCODING,
    HDR__X_TRACE,
    HDR__X_COMPLAINTS_TO,
    HDR__NNTP_POSTING_DATE,
    HDR__XREF,
    HDR__INJECTION_DATE,
    HDR__INJECTION_INFO,
    HDR__SUMMARY,
    HDR__KEYWORDS,
    HDR__USER_AGENT,
    HDR__DATE_RECEIVED,
    HDR__POSTING_VERSION,
    HDR__RELAY_VERSION,
    HDR__CC,
    HDR__BCC,
    HDR__TO,
    HDR__ARCHIVED_AT,
    HDR__ALSO_CONTROL,
    HDR__ARTICLE_NAMES,
    HDR__ARTICLE_UPDATES,
    HDR__SEE_ALSO,
    HDR__CANCEL_KEY,
    HDR__CANCEL_LOCK,
};
