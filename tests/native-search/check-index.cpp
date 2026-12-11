// Read only synthetic fixture index counts. No message text or document values.
#include <xapian.h>
#include <filesystem>
#include <iostream>
#include <string>
int main(int argc, char **argv) {
    if (!std::filesystem::is_directory("/qualification-image") || argc != 2 ||
        std::string(argv[1]).rfind("/fixture/", 0) != 0) return 2;
    Xapian::Database db(argv[1]);
    std::cout << "{\"documents\":" << db.get_doccount()
              << ",\"qualified_documents\":" << db.get_termfreq("XEXACT2")
              << ",\"proof_documents\":" << db.get_termfreq("XP1")
              << ",\"body_proof_complete_documents\":" << (db.get_termfreq("XP1cB")+db.get_termfreq("XP2cB"))
              << ",\"byte_body_proof_complete_documents\":" << db.get_termfreq("XP1cB")
              << ",\"stored_body_proof_complete_documents\":" << db.get_termfreq("XP2cB")
              << ",\"stored_header_proof_complete_documents\":" << db.get_termfreq("XP2cH")
              << ",\"legacy_qualified_documents\":" << db.get_termfreq("XEXACT1")
              << ",\"body_complete_documents\":" << db.get_termfreq("XN2ck")
              << ",\"text_complete_documents\":" << db.get_termfreq("XN3ca")
              << ",\"subject_complete_documents\":" << db.get_termfreq("XN2cb") << "}\n";
}
