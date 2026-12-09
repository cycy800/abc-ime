// verify_news.cpp — 新闻段落「简拼/全拼/混拼」三种输入法逐段拆字验证（2026-12-07）
// 爸爸指示：不检查词库（缺词正常，以后补充）；没有词的继续拆，直到单字。
// 本工具模拟智能ABC整段输入：对每个词用方法编码，词库有完整词则选词；
// 没有则拆成单字，逐字用单字编码出字。验证「拆到单字」机制能否总还原整段。
// 编译：g++ -std=c++17 -O2 -mconsole -static -I.. verify_news.cpp ../abc_core.cpp -o verify_news.exe
#include <cstdio>
#include <string>
#include <vector>
#include <algorithm>
#include <cstring>
#include "abc_core.h"

struct Word {
    const char* text;   // 目标词
    const char* full;   // 全拼
    const char* jian;   // 简拼（各字声母）
    const char* mix;    // 混拼（首全拼+尾声母）
};

// 单字拼音（缺词拆单字用）
struct Zi {
    const char* text;
    const char* full;
};

static int posIn(const std::vector<abc::Candidate>& c, const std::string& t) {
    for (int i = 0; i < (int)c.size(); ++i) if (c[i].text == t) return i;
    return -1;
}

int main() {
    abc::Engine e;
    std::string err;
    const char* dataDir =
        "../data";
    if (!e.load(dataDir, &err)) { std::printf("load fail: %s\n", err.c_str()); return 1; }
    std::printf("词库已加载\n\n");

    const Word words[] = {
        // 已收录词
        {"教育部","jiaoyubu","jyb","jiaoyb"},
        {"召开","zhaokai","zk","zhaok"},
        {"宣布","xuanbu","xb","xuanb"},
        {"我国","woguo","wg","wog"},
        {"中小学","zhongxiaoxue","zxx","zhongxx"},
        {"幼儿园","youeryuan","yey","youry"},
        {"设置","shezhi","sz","shez"},
        {"意味着","yiweizhe","ywz","yiwez"},
        {"学生","xuesheng","xs","xues"},
        {"要求","yaoqiu","yq","yaoq"},
        {"达到","dadao","dd","dad"},
        {"警察","jingcha","jc","jingc"},
        {"警车","jingche","jc","jingc"},
        {"未来","weilai","wl","weil"},
        {"家长","jiazhang","jz","jiaz"},
        {"无需","wuxu","wx","wux"},
        {"担心","danxin","dx","danx"},
        {"值班","zhiban","zb","zhib"},
        {"占用","zhanyong","zy","zhany"},
        {"工作","gongzuo","gz","gongz"},
        {"生活","shenghuo","sh","shengh"},
        {"时间","shijian","sj","shij"},
        // 缺词（词库未收录，需拆单字）
        {"新闻发布会","xinwenfabuhui","xwfbh","xinwenfbh"},
        {"公安机关","gonganjiguan","gajg","gongajg"},
        {"护学岗","huxuegang","hxg","huxueg"},
        {"上下学","shangxiaxue","sxx","shangxx"},
        {"护学","huxue","hx","hux"},
        {"警灯","jingdeng","jd","jingd"},
    };

    // 单字拼音表（用于缺词拆字）
    const Zi zis[] = {
        {"新","xin"},{"闻","wen"},{"发","fa"},{"布","bu"},{"会","hui"},
        {"公","gong"},{"安","an"},{"机","ji"},{"关","guan"},
        {"护","hu"},{"学","xue"},{"岗","gang"},
        {"上","shang"},{"下","xia"},
        {"警","jing"},{"灯","deng"},
        {"家","jia"},{"长","zhang"},
        {"占","zhan"},{"用","yong"},
        {"幼","you"},{"儿","er"},{"园","yuan"},
        {"意","yi"},{"味","wei"},{"着","zhe"},
        {"车","che"},
    };

    struct Method { const char* name; const char* Word::*field; };
    const Method methods[] = {
        {"全拼", &Word::full},
        {"简拼", &Word::jian},
        {"混拼", &Word::mix},
    };

    int nWord = (int)(sizeof(words)/sizeof(words[0]));
    // 诊断：全拼「设置」候选首位是什么（词频263000却pos=1 的可疑点）
    {
        auto c = e.convert("shezhi");
        std::printf("【诊断】全拼 shezhi 前5候选：");
        for (int i = 0; i < (int)c.size() && i < 5; ++i)
            std::printf("%s ", c[i].text.c_str());
        std::printf("\n");
        auto c2 = e.convert("jc");
        std::printf("【诊断】简拼 jc 前8候选：");
        for (int i = 0; i < (int)c2.size() && i < 8; ++i)
            std::printf("%s ", c2[i].text.c_str());
        std::printf("\n\n");
    }
    for (const auto& m : methods) {
        int okWord = 0, splitWord = 0, failZi = 0;
        std::printf("======== 方法：%s ========\n", m.name);
        for (const auto& w : words) {
            std::string code = w.*(m.field);
            auto cands = e.convert(code);
            int pos = posIn(cands, w.text);
            if (pos >= 0) {
                ++okWord;
                std::printf("  %-8s [%s] 选词 pos=%d ✓\n", w.text, code.c_str(), pos);
            } else {
                // 没词：拆单字
                ++splitWord;
                std::printf("  %-8s [%s] 无完整词 -> 拆单字：", w.text, code.c_str());
                std::string zres;
                bool okAll = true;
                for (int i = 0; i < (int)strlen(w.text); ) {
                    // 取一个字（UTF-8 3字节）
                    std::string zi = std::string(w.text).substr(i, 3);
                    i += 3;
                    std::string zp = "";
                    for (const auto& z : zis) if (z.text == zi) { zp = z.full; break; }
                    if (zp.empty()) { zres += "?"; okAll = false; continue; }
                    auto zc = e.convert(zp);
                    int zpz = posIn(zc, zi);
                    if (zpz >= 0) { zres += zi; }
                    else { zres += "[" + zi + "?]"; okAll = false; ++failZi; }
                }
                std::printf("%s %s\n", zres.c_str(), okAll ? "✓" : "← 有单字拆不出!");
            }
        }
        std::printf("  —— %s：直接选词 %d，拆单字 %d，单字拆不出 %d（共%d词）\n\n",
                    m.name, okWord, splitWord, failZi, nWord);
    }

    std::printf("=== 完成。缺词已按「拆到单字」处理，以上标注的「单字拆不出」为需修正点 ===\n");
    return 0;
}
