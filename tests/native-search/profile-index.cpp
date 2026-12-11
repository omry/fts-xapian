// Offline compaction of disposable fixture indexes only. Never a production tool.
#include <xapian.h>
#include <filesystem>
#include <iostream>
#include <chrono>
#include <string>
static uint64_t bytes(const std::string &p){uint64_t n=0;for(auto &f:std::filesystem::directory_iterator(p))if(f.is_regular_file())n+=f.file_size();return n;}
int main(int argc,char**argv){
 if(argc!=3||!std::filesystem::is_directory("/qualification-image"))return 2;
 std::string input=argv[1],output=argv[2];
 if(!input.starts_with("/fixture/")||!output.starts_with("/fixture/")||std::filesystem::exists(output))return 2;
 try {
  auto start=std::chrono::steady_clock::now();Xapian::Database source(input);
  source.compact(output,Xapian::DBCOMPACT_NO_RENUMBER);Xapian::Database dest(output);
  if(source.get_doccount()!=dest.get_doccount()||source.get_termfreq("XP1")!=dest.get_termfreq("XP1"))return 3;
  auto a=source.valuestream_begin(1),b=dest.valuestream_begin(1);
  for(;a!=source.valuestream_end(1)&&b!=dest.valuestream_end(1);++a,++b)if(a.get_docid()!=b.get_docid()||*a!=*b)return 3;
  if(a!=source.valuestream_end(1)||b!=dest.valuestream_end(1))return 3;
  uint64_t terms=0;for(auto t=dest.allterms_begin();t!=dest.allterms_end();++t)++terms;
  std::cout<<"{\"source_file_bytes\":"<<bytes(input)<<",\"compacted_file_bytes\":"<<bytes(output)<<",\"documents\":"<<dest.get_doccount()<<",\"terms\":"<<terms<<",\"average_document_length\":"<<dest.get_avlength()<<",\"uid_stream_equal\":true,\"seconds\":"<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<"}\n";
 }catch(const Xapian::Error&e){std::cerr<<e.get_description()<<"\n";return 1;}
}
