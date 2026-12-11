#pragma once
#include <string>
#include <cctype>
#include <vector>
#include <cstdint>

namespace foldtail {
// Internal contexts for JavaScript styled by the HTML lexer, not lexer IDs.
inline constexpr int htmlJavaScript=-1,htmlAspJavaScript=-2;
inline constexpr int htmlCss=-3;
inline constexpr int userDefined=152; // SCLEX_USER in the Notepad++ / Lexilla build.
inline constexpr int userFolderCode1Style=13;
namespace lexerId {
inline constexpr int python=2,cpp=3,cppNoCase=35,html=4,xml=5,perl=6;
inline constexpr int css=38,yaml=48,php=69,r=86,powerShell=88,rust=111,json=120;
}
// Keep lexer-specific styles and folding traits in one profile. This prevents
// adding a lexer to the supported list while forgetting its comment/operator
// styles or its indentation-folding behavior.
struct StyleSet {
    std::uint64_t low{},high{};
    constexpr bool contains(int style) const {
        return style>=0 && style<128 && (style<64 ? (low&(std::uint64_t{1}<<style))!=0 :
            (high&(std::uint64_t{1}<<(style-64)))!=0);
    }
};
template<int... Styles> constexpr StyleSet styleSet() {
    StyleSet result{};
    ((Styles<64 ? result.low|=(std::uint64_t{1}<<Styles) :
        result.high|=(std::uint64_t{1}<<(Styles-64))),...);
    return result;
}
struct LexerProfile {
    int lexer,operatorStyle,lineCommentStyle;
    bool indentationBased,squareArrayClose;
    StyleSet comments,blockComments;
};
inline constexpr LexerProfile lexerProfiles[]={
    {htmlCss,5,9,false,false,styleSet<9>(),styleSet<9>()},
    {htmlAspJavaScript,65,58,false,false,styleSet<57,58,59>(),styleSet<57,59>()},
    {htmlJavaScript,50,43,false,false,styleSet<42,43,44>(),styleSet<42,44>()},
    {lexerId::python,10,1,true,false,styleSet<1,12>(),styleSet<>()},
    {lexerId::cpp,10,2,false,false,styleSet<1,2,3,15,17,18>(),styleSet<1,3,17,18>()},
    {lexerId::html,10,9,false,false,styleSet<9>(),styleSet<>()},
    {lexerId::xml,10,9,false,false,styleSet<9>(),styleSet<>()},
    {lexerId::perl,10,2,false,false,styleSet<2,3>(),styleSet<>()},
    {lexerId::cppNoCase,10,2,false,false,styleSet<1,2,3,15,17,18>(),styleSet<1,3,17,18>()},
    {lexerId::css,5,9,false,false,styleSet<9>(),styleSet<9>()},
    {lexerId::yaml,10,1,true,false,styleSet<1>(),styleSet<>()},
    {lexerId::php,127,125,false,false,styleSet<124,125>(),styleSet<124>()},
    {lexerId::r,8,1,false,false,styleSet<1>(),styleSet<>()},
    {lexerId::powerShell,6,1,false,false,styleSet<1,13,16>(),styleSet<>()},
    {lexerId::rust,16,2,false,false,styleSet<1,2,3,4>(),styleSet<1,3>()},
    {lexerId::json,8,6,false,true,styleSet<6,7>(),styleSet<>()},
    {userDefined,userFolderCode1Style,2,false,false,styleSet<1,2>(),styleSet<1>()},
};
inline constexpr const LexerProfile* profile(int lexer) {
    // Profiles are sorted by lexer ID so frequent per-character style checks
    // remain logarithmic instead of scanning the whole language list.
    size_t first=0,last=sizeof(lexerProfiles)/sizeof(lexerProfiles[0]);
    while(first<last) {
        const auto middle=first+(last-first)/2;
        if(lexerProfiles[middle].lexer<lexer) first=middle+1;
        else last=middle;
    }
    return first<sizeof(lexerProfiles)/sizeof(lexerProfiles[0]) && lexerProfiles[first].lexer==lexer?
        &lexerProfiles[first]:nullptr;
}
inline bool supported(int lexer) {return profile(lexer)!=nullptr;}
inline bool comment(int lexer,int style) {
    const auto* rules=profile(lexer);
    return rules && rules->comments.contains(style);
}
inline int operatorStyle(int lexer) {
    const auto* rules=profile(lexer);
    return rules?rules->operatorStyle:10;
}
inline int singleLineCommentStyle(int lexer) {
    const auto* rules=profile(lexer);
    return rules?rules->lineCommentStyle:1;
}
inline bool blockComment(int lexer,int style) {
    const auto* rules=profile(lexer);
    return rules && rules->blockComments.contains(style);
}
inline bool indentationBased(int lexer) {
    const auto* rules=profile(lexer);
    return rules && rules->indentationBased;
}
struct HtmlStart { size_t end=std::string::npos; std::string name; };
inline bool htmlNameChar(unsigned char c) {return std::isalnum(c) || c=='-' || c==':' || c=='_';}
inline std::string lowerTag(std::string text) {
    for(auto& c:text) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
template<class StyleAt> HtmlStart htmlStart(const std::string& text,StyleAt styleAt,bool xml=false) {
    const auto start=text.find_first_not_of(" \t");
    if(start==std::string::npos || start+1>=text.size() || text[start]!='<' ||
        !std::isalpha(static_cast<unsigned char>(text[start+1])) ||
        (styleAt(start)!=1 && styleAt(start)!=2)) return {};
    auto nameEnd=start+1;
    while(nameEnd<text.size() && htmlNameChar(static_cast<unsigned char>(text[nameEnd]))) ++nameEnd;
    char quote=0;
    for(auto i=nameEnd;i<text.size();++i) {
        const auto c=text[i];
        if(quote) {if(c==quote) quote=0;continue;}
        if(c=='\'' || c=='"') {quote=c;continue;}
        if(c=='>') {
            auto previous=i;
            while(previous>nameEnd && std::isspace(static_cast<unsigned char>(text[previous-1]))) --previous;
            if(previous>nameEnd && text[previous-1]=='/') return {};
            auto name=text.substr(start+1,nameEnd-start-1);
            return {i+1,xml?name:lowerTag(name)};
        }
    }
    return {};
}
template<class StyleAt> std::string htmlTail(const std::string& text,const std::string& name,StyleAt styleAt,bool xml=false) {
    for(size_t start=0;(start=text.find("</",start))!=std::string::npos;++start) {
        if(styleAt(start)!=1 && styleAt(start)!=2) continue;
        auto end=start+2;
        while(end<text.size() && htmlNameChar(static_cast<unsigned char>(text[end]))) ++end;
        auto closingName=text.substr(start+2,end-start-2);
        if((xml?closingName:lowerTag(closingName))!=name) continue;
        auto close=end;
        while(close<text.size() && std::isspace(static_cast<unsigned char>(text[close]))) ++close;
        if(close>=text.size() || text[close]!='>') continue;
        const auto last=text.find_last_not_of(" \t\r\n");
        return text.substr(start,last-start+1);
    }
    return {};
}
template<class StyleAt>
std::string tail(const std::string& text, int lexer, StyleAt styleAt) {
    const auto* rules=profile(lexer);
    if (!rules) return "";
    std::string out;
    size_t brace=std::string::npos;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto style=styleAt(i);
        if (rules->comments.contains(style)) continue;
        // Only syntax operators count: braces inside strings are not block endings.
        const bool op=style==rules->operatorStyle;
        if (brace==std::string::npos && (text[i]=='}' || (rules->squareArrayClose && text[i]==']')) && op) brace=out.size();
        out += text[i];
    }
    const auto start = brace!=std::string::npos ? brace : out.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    const auto end = out.find_last_not_of(" \t\r\n");
    out = out.substr(start, end - start + 1);
    // A closing brace keeps its entire non-comment suffix, including arguments.
    if (out.size() > 256) return "";
    if (brace==std::string::npos && out.find_first_not_of("] );,\t")!=std::string::npos) return "";
    if (out.find_first_of("}])") == std::string::npos) return "";
    return out;
}
inline std::string display(const std::string& suffix) {
    return suffix.empty() ? "" : "\xE2\x80\xA6 " + suffix;
}
inline std::string withoutEol(std::string text) {
    while(!text.empty() && (text.back()=='\r' || text.back()=='\n')) text.pop_back();
    return text;
}
inline std::wstring preview(std::vector<std::wstring> lines,bool more,size_t tabWidth) {
    std::wstring result;
    const auto count=lines.size()>10?10:lines.size();
    const auto nextTab=[tabWidth](size_t column) {return column+tabWidth-column%tabWidth;};
    const auto indentColumns=[&](const std::wstring& line,size_t end) {
        size_t column=0;
        for(size_t i=0;i<end;++i) column=line[i]==L'\t'?nextTab(column):column+1;
        return column;
    };
    size_t baseIndent=0;
    for(size_t i=0;i<count;++i) {
        const auto first=lines[i].find_first_not_of(L" \t\r\n");
        if(first==std::wstring::npos) continue;
        baseIndent=indentColumns(lines[i],first);
        break;
    }
    for(size_t i=0;i<count;++i) {
        auto& line=lines[i];
        while(!line.empty() && (line.back()==L'\r' || line.back()==L'\n')) line.pop_back();
        const auto first=line.find_first_not_of(L" \t");
        if(first==std::wstring::npos) line.clear();
        else if(baseIndent) {
            const auto columns=indentColumns(line,first);
            line.replace(0,first,columns>baseIndent?columns-baseIndent:0,L' ');
        }
        if(i) result+=L"\r\n";
        result+=line;
    }
    if(more || lines.size()>10) {
        size_t indent=0;
        // Centre approximately below the final visible nonblank line.
        for(size_t i=count;i>0;--i) {
            const auto& line=lines[i-1];
            const auto first=line.find_first_not_of(L" \t\r\n");
            const auto last=line.find_last_not_of(L" \t\r\n");
            if(first==std::wstring::npos) continue;
            size_t column=0,leading=0;
            for(size_t j=0;j<=last;++j) {
                if(j==first) leading=column;
                const auto c=line[j];
                if(c==L'\t') column=nextTab(column);
                else column+=((c>=0x2E80 && c<=0xA4CF) ||
                    (c>=0xAC00 && c<=0xD7A3) || (c>=0xF900 && c<=0xFAFF) ||
                    (c>=0xFF01 && c<=0xFF60))?2:1;
            }
            indent=leading+(column-leading)/2;
            break;
        }
        result+=L"\r\n"+std::wstring(indent,L' ')+L"\u22EE";
    }
    return result;
}
}
