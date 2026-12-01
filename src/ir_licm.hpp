#pragma once
// Conservative natural-loop invariant hoisting for the ToyC LLVM IR subset.
// Only total, side-effect-free i32 instructions are movable. Their operands
// must be constants, function parameters, or SSA definitions dominating the
// unique preheader. No load/store/division/call/phi are ever hoisted here.
#include <algorithm>
#include <regex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace toyc_ir_licm {
using std::string;using std::vector;using Ints=std::set<int>;
static string trim(const string&s){auto a=s.find_first_not_of(" \t\r"),b=s.find_last_not_of(" \t\r");return a==string::npos?"":s.substr(a,b-a+1);}
struct BB{string name;vector<int>lines,preds,succs;Ints dom;bool reachable=false;};
static vector<string> refs(const string&s){
 static const std::regex v(R"(%[A-Za-z_][A-Za-z0-9_.]*)");
 vector<string>r;for(std::sregex_iterator it(s.begin(),s.end(),v),end;it!=end;++it)r.push_back(it->str());return r;
}
static bool isTotal(const string&rhs){
 static const std::regex k(R"(^(add|sub|mul) i32 |^icmp (eq|ne|slt|sle|sgt|sge) i32 |^zext i1 )");
 return std::regex_search(rhs,k);
}
static void apply(vector<string>&lines){
 // Rebuild analyses after each transformation, allowing nested loops to
 // hoist through successive preheaders without changing any CFG edges.
 for(int iteration=0;iteration<8;++iteration){
  vector<BB>blocks;std::unordered_map<string,int>ids;
  int current=-1;
  for(size_t i=0;i<lines.size();++i){
   string t=trim(lines[i]);
   if(!t.empty()&&t.back()==':'&&t.find(' ')==string::npos){
    current=static_cast<int>(blocks.size());blocks.push_back({t.substr(0,t.size()-1),{},{},{},{},false});ids[blocks.back().name]=current;
   }else if(current>=0&&t!="}"&&!t.empty())blocks[current].lines.push_back(static_cast<int>(i));
  }
  if(blocks.empty())return;
  static const std::regex target(R"(label %([A-Za-z0-9_.]+))");
  for(size_t k=0;k<blocks.size();++k){
   if(blocks[k].lines.empty())continue;
   string term=trim(lines[blocks[k].lines.back()]);
   for(std::sregex_iterator it(term.begin(),term.end(),target),end;it!=end;++it){
    auto jt=ids.find((*it)[1].str());if(jt==ids.end())continue;
    blocks[k].succs.push_back(jt->second);blocks[jt->second].preds.push_back(static_cast<int>(k));
   }
  }
  vector<int>reach{0};blocks[0].reachable=true;
  for(size_t k=0;k<reach.size();++k)for(int j:blocks[reach[k]].succs)
   if(!blocks[j].reachable){blocks[j].reachable=true;reach.push_back(j);}
  Ints all(reach.begin(),reach.end());
  for(size_t k=0;k<blocks.size();++k)blocks[k].dom=k==0?Ints{0}:all;
  for(int round=0;round<100;++round){
   bool changed=false;
   for(size_t k=1;k<blocks.size();++k)if(blocks[k].reachable){
    Ints d;bool first=true;
    for(int p:blocks[k].preds)if(blocks[p].reachable){
     if(first){d=blocks[p].dom;first=false;}
     else{Ints inter;std::set_intersection(d.begin(),d.end(),blocks[p].dom.begin(),blocks[p].dom.end(),std::inserter(inter,inter.begin()));d.swap(inter);}
    }
    d.insert(static_cast<int>(k));if(d!=blocks[k].dom){blocks[k].dom.swap(d);changed=true;}
   }
   if(!changed)break;
  }
  std::unordered_map<string,int>defBlock;
  for(size_t k=0;k<blocks.size();++k)for(int li:blocks[k].lines){
   string t=trim(lines[li]);auto at=t.find(" = ");
   if(at!=string::npos)defBlock[t.substr(0,at)]=static_cast<int>(k);
  }
  // Source-level function arguments are pseudo-SSA inputs dominating entry.
  std::unordered_set<string>args;
  for(const auto&line:lines)if(trim(line).rfind("define ",0)==0){
   auto a=line.find('('),b=line.rfind(')');
   if(a!=string::npos&&b!=string::npos)for(const auto&v:refs(line.substr(a,b-a+1)))args.insert(v);
   break;
  }
  bool moved=false;
  for(int latch:reach){
   for(int head:blocks[latch].succs){
    if(!blocks[latch].dom.count(head)||head==latch)continue;
    Ints loop{head,latch};vector<int>queue{latch};
    for(size_t qi=0;qi<queue.size();++qi){
     for(int p:blocks[queue[qi]].preds)if(!loop.count(p)){
      loop.insert(p);if(p!=head)queue.push_back(p);
     }
    }
    vector<int>outside;
    for(int p:blocks[head].preds)if(!loop.count(p)&&blocks[p].reachable)outside.push_back(p);
    if(outside.size()!=1)continue;
    int pre=outside[0];
    if(blocks[pre].succs.size()!=1||blocks[pre].succs.front()!=head)continue;
    if(blocks[pre].lines.empty())continue;
    int beforeTerm=blocks[pre].lines.back();
    if(trim(lines[beforeTerm])!="br label %"+blocks[head].name)continue;
    std::unordered_set<string>available;
    for(const auto&p:defBlock)if(!loop.count(p.second)&&blocks[pre].dom.count(p.second))available.insert(p.first);
    available.insert(args.begin(),args.end());
    vector<int>selected;
    // Candidate instructions are considered in textual order. Repeat so a
    // chain of arithmetic dependencies can be moved together.
    bool progress=true;
    while(progress){
     progress=false;
     for(int b:loop){
      if(!blocks[b].reachable)continue;
      for(int li:blocks[b].lines){
       if(std::find(selected.begin(),selected.end(),li)!=selected.end())continue;
       string inst=trim(lines[li]);auto eq=inst.find(" = ");
       if(eq==string::npos)continue;
       string lhs=inst.substr(0,eq),rhs=inst.substr(eq+3);
       if(!isTotal(rhs))continue;
       bool ok=true;
       for(const auto&operand:refs(rhs))if(!available.count(operand)){ok=false;break;}
       if(!ok)continue;
       available.insert(lhs);selected.push_back(li);progress=true;
      }
     }
    }
    if(selected.empty())continue;
    std::sort(selected.begin(),selected.end());
    vector<string>inserted;for(int li:selected)inserted.push_back(lines[li]);
    std::unordered_set<int>erase(selected.begin(),selected.end());
    vector<string>updated;updated.reserve(lines.size());
    for(size_t i=0;i<lines.size();++i){
     if(static_cast<int>(i)==beforeTerm)updated.insert(updated.end(),inserted.begin(),inserted.end());
     if(!erase.count(static_cast<int>(i)))updated.push_back(lines[i]);
    }
    lines.swap(updated);moved=true;break;
   }
   if(moved)break;
  }
  if(!moved)break;
 }
}
}
