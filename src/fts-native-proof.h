/* Copyright (c) 2026. LGPL-2.1, like the containing fts-xapian project.
   Positive proofs of native substring matches, never inferred from token bags.
   Single word/delimiter terms prove presence; compressed native BODY data
   resolves remaining substrings. Legacy positional proofs remain readable. */
#include <array>
static constexpr size_t NATIVE_PROOF_BYTES=1024*1024;
static constexpr size_t NATIVE_PROOF_KEY=256;
static constexpr size_t NATIVE_PROOF_PIECE=200;
static bool native_word_byte(unsigned char c) {
    return c>=128 || (c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9');
}
static std::string native_proof_prefix(unsigned int stream,bool word) {
    return std::string(word?"XP1w":"XP1b")+char('a'+stream);
}
static std::string native_word_presence(unsigned int stream,const std::string &key) {
    return std::string("XP2w")+char('a'+stream)+key;
}
struct native_proofs {
    struct stream {
        Xapian::termpos byte_position=0;
        std::string piece;
        bool has_piece=false,word=false,oversize=false,complete=true,blocked=false;
    };
    Xapian::Document &doc;
    std::array<stream,2> streams; // 0 native BODY; 1 TEXT headers, separate from BODY.
    size_t bytes=0,postings=0;
    std::string body;
    explicit native_proofs(Xapian::Document &document):doc(document) {}
    void flush(unsigned int h) {
        auto &s=streams[h];
        if(!s.has_piece)return;
        if(!s.oversize && !s.piece.empty() && (s.word || s.piece.find('\0')==std::string::npos)) {
            doc.add_boolean_term(native_word_presence(h,s.piece));
            ++postings;
        }
        s.piece.clear();s.has_piece=false;s.oversize=false;
    }
    void gap() {
        // A non-NUL query cannot match across a native MIME-part reset.
        if(!body.empty() && body.back()!='\0')body.push_back('\0');
        for(unsigned int h=0;h<2;++h){flush(h);streams[h].byte_position+=2;}
    }
    void add(unsigned int h,const void *ptr,size_t size) {
        auto &s=streams[h];const auto *data=static_cast<const unsigned char*>(ptr);
        if(s.blocked)return;
        for(size_t i=0;i<size;++i) {
            if(bytes==NATIVE_PROOF_BYTES){s.complete=false;s.blocked=true;flush(h);return;}
            unsigned char c=data[i];
            if(h!=0) {
                doc.add_posting(native_proof_prefix(h,false)+char(c),++s.byte_position);
                ++postings;
            }
            if(h==0)body.push_back(c);
            ++bytes;
            bool word=native_word_byte(c);
            if(s.has_piece && word!=s.word)flush(h);
            if(!s.has_piece){s.has_piece=true;s.word=word;}
            if(s.piece.size()<NATIVE_PROOF_PIECE)s.piece.push_back(c);
            else s.oversize=true;
        }
    }
    void finish(bool supported) {
        flush(0);flush(1);
        if(!supported)return;
        doc.add_boolean_term("XP1");
        {
            // Xapian compresses document data; no separate codec or store.
            doc.set_data(std::string("XP2\0",4)+body);
            doc.add_boolean_term("XP2");
            if(streams[0].complete)doc.add_boolean_term("XP2cB");
            if(streams[1].complete)doc.add_boolean_term("XP2cH");
        }
    }
};
static Xapian::Query native_proof_query(unsigned int stream,const std::string &key,bool word) {
    if(key.empty()||key.size()>NATIVE_PROOF_KEY)return Xapian::Query::MatchNothing;
    std::vector<Xapian::Query> parts;
    std::string prefix=native_proof_prefix(stream,word);
    if(!word) {
        for(unsigned char c:key)parts.emplace_back(prefix+char(c));
    }else {
        size_t start=0;
        for(size_t i=1;i<=key.size();++i) {
            if(i<key.size()&&native_word_byte(key[i])==native_word_byte(key[start]))continue;
            if(i-start>NATIVE_PROOF_PIECE)return Xapian::Query::MatchNothing;
            parts.emplace_back(prefix+key.substr(start,i-start));start=i;
        }
    }
    if(word && parts.size()==1)parts[0]=Xapian::Query(Xapian::Query::OP_OR,
        parts[0],Xapian::Query(native_word_presence(stream,key)));
    return parts.size()==1?parts[0]:Xapian::Query(Xapian::Query::OP_PHRASE,parts.begin(),parts.end(),parts.size());
}
static Xapian::Query native_proof_key(unsigned int scope,const std::string &key,bool word) {
    Xapian::Query proof=native_proof_query(0,key,word);
    if(scope==NATIVE_TEXT)proof=Xapian::Query(Xapian::Query::OP_OR,proof,native_proof_query(1,key,word));
    return Xapian::Query(Xapian::Query::OP_AND,Xapian::Query("XP1"),proof);
}
static bool native_subset(const Xapian::Database &db,const Xapian::Query &upper,const Xapian::Query &lower) {
    Xapian::Enquire e(db);e.set_weighting_scheme(Xapian::BoolWeight());
    e.set_query(Xapian::Query(Xapian::Query::OP_AND_NOT,upper,lower));
    return e.get_mset(0,1).empty();
}
