// Synthetic guest only: hold a test database lock without changing documents.
#include <xapian.h>
#include <filesystem>
#include <fstream>
#include <thread>
#include <chrono>
#include <string>
int main(int argc,char** argv) {
    if (argc!=3 || !std::filesystem::exists("/qualification-image") ||
        std::string(argv[1]).rfind("/fixture/",0)!=0) return 2;
    double seconds=std::stod(argv[2]);
    if (seconds<0 || seconds>15) return 2;
    Xapian::WritableDatabase db(argv[1],Xapian::DB_OPEN);
    std::ofstream("/fixture/lock-ready") << "ready\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(int(seconds*1000)));
    db.close();
}
