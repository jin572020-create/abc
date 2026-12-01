#pragma once
// Function-wide SSA liveness and interference-based graph coloring.
// This is included after native_toyc::Func is defined, inside native_toyc.
// Registers are restricted to callee-saved s1..s11. Uncolored values retain
// their existing stack locations (conservative spill fallback).
namespace regalloc {
using Names = std::unordered_set<string>;
static std::vector<string> namesIn(const string&text,const Names&defs){
 static const std::regex token(R"(%[A-Za-z_][A-Za-z0-9_.]*)");
 std::vector<string>v;
 for(std::sregex_iterator it(text.begin(),text.end(),token),end;it!=end;++it)
  if(defs.count(it->str()))v.push_back(it->str());
 return v;
}
static std::unordered_map<string,string> assign(
 const Func&f,const std::unordered_map<string,int>&freq,
 const Names&ssaDefs,const Names&allocas){
 const size_t n=f.blocks.size();
 if(n==0)return {};
 std::unordered_map<string,int>bid;
 for(size_t i=0;i<n;++i)bid[f.blocks[i].name]=static_cast<int>(i);
 std::vector<std::vector<int>>succ(n);
 std::vector<Names>use(n),def(n),phiDefs(n),liveIn(n),liveOut(n);
 static const std::regex target(R"(label %([A-Za-z0-9_.]+))");
 for(size_t i=0;i<n;++i){
  const auto&b=f.blocks[i];
  for(const auto&ins:b.ins){
   if(ins.opcode=="phi" && ssaDefs.count(ins.lhs))phiDefs[i].insert(ins.lhs);
  }
  def[i]=phiDefs[i];
  for(const auto&ins:b.ins){
   if(ins.opcode=="phi")continue;
   string rhs=ins.lhs.empty()?ins.raw:ins.raw.substr(ins.raw.find(" = ")+3);
   for(const auto&v:namesIn(rhs,ssaDefs))if(!def[i].count(v))use[i].insert(v);
   if(ssaDefs.count(ins.lhs))def[i].insert(ins.lhs);
  }
  if(!b.ins.empty()){
   const auto&term=b.ins.back();
   if(term.opcode=="br")for(std::sregex_iterator it(term.raw.begin(),term.raw.end(),target),end;it!=end;++it){
    auto jt=bid.find((*it)[1].str());if(jt!=bid.end())succ[i].push_back(jt->second);
   }
  }
 }
 auto edgePhiUses=[&](size_t pred,int successor){
  Names values;
  const auto&b=f.blocks[static_cast<size_t>(successor)];
  const string&label=f.blocks[pred].name;
  static const std::regex incoming(R"(\[\s*([^,]+),\s*%([A-Za-z0-9_.]+)\s*\])");
  for(const auto&ins:b.ins)if(ins.opcode=="phi"){
   for(std::sregex_iterator it(ins.raw.begin(),ins.raw.end(),incoming),end;it!=end;++it)
    if((*it)[2].str()==label){
     for(const auto&v:namesIn((*it)[1].str(),ssaDefs))values.insert(v);
    }
  }
  return values;
 };
 // Backward fixed-point liveness, with phi operands interpreted on CFG edges.
 for(int round=0;round<1000;++round){
  bool changed=false;
  for(size_t k=n;k>0;--k){size_t i=k-1;Names out;
   for(int j:succ[i]){
    for(const auto&v:liveIn[static_cast<size_t>(j)])
     if(!phiDefs[static_cast<size_t>(j)].count(v))out.insert(v);
    auto uses=edgePhiUses(i,j);out.insert(uses.begin(),uses.end());
   }
   Names in=use[i];
   for(const auto&v:out)if(!def[i].count(v))in.insert(v);
   if(in!=liveIn[i]||out!=liveOut[i]){liveIn[i]=std::move(in);liveOut[i]=std::move(out);changed=true;}
  }
  if(!changed)break;
  if(round==999)return {}; // fail closed, keep stack lowering
 }
 std::unordered_map<string,Names> graph;
 for(const auto&v:ssaDefs)if(!allocas.count(v))graph[v];
 auto edge=[&](const string&a,const string&b){
  if(a==b||!graph.count(a)||!graph.count(b))return;
  graph[a].insert(b);graph[b].insert(a);
 };
 auto clique=[&](const Names&live){
  for(const auto&a:live)for(const auto&b:live)if(a<b)edge(a,b);
 };
 for(size_t i=0;i<n;++i){
  Names live=liveOut[i];clique(live);clique(liveIn[i]);
  const auto&b=f.blocks[i];
  for(auto it=b.ins.rbegin();it!=b.ins.rend();++it){
   const auto&ins=*it;
   if(!ins.lhs.empty()&&graph.count(ins.lhs)){
    for(const auto&v:live)edge(ins.lhs,v);
    live.erase(ins.lhs);
   }
   if(ins.opcode=="phi")continue;
   string rhs=ins.lhs.empty()?ins.raw:ins.raw.substr(ins.raw.find(" = ")+3);
   for(const auto&v:namesIn(rhs,ssaDefs))live.insert(v);
  }
 }
 // Benefit-first optimistic greedy coloring; spill is an existing frame slot.
 std::vector<string>ranked;
 for(const auto&p:graph)ranked.push_back(p.first);
 std::sort(ranked.begin(),ranked.end(),[&](const string&a,const string&b){
  int fa=freq.count(a)?freq.at(a):0,fb=freq.count(b)?freq.at(b):0;
  if(fa!=fb)return fa>fb;
  if(graph[a].size()!=graph[b].size())return graph[a].size()>graph[b].size();
  return a<b;
 });
 const char* colors[]={"s1","s2","s3","s4","s5","s6","s7","s8","s9","s10","s11"};
 std::unordered_map<string,string> result;
 for(const auto&v:ranked){
  bool used[11]={};
  for(const auto&neighbor:graph[v]){
   auto it=result.find(neighbor);if(it==result.end())continue;
   for(int c=0;c<11;++c)if(it->second==colors[c])used[c]=true;
  }
  for(int c=0;c<11;++c)if(!used[c]){result[v]=colors[c];break;}
 }
 return result;
}
}
