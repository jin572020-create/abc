#pragma once
// Conservative, manually implemented AST interprocedural and loop passes.
// All inlining candidates are straight-line, side-effect-free and total.
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include <map>
#include <cstdint>
#include <climits>
namespace toyc_advanced {
using std::string;
using std::vector;
using std::unordered_map;
using std::unordered_set;
static Node clone(const Node&x){
 if(!x)return {};
 auto n=std::make_shared<AST>(*x);n->children.clear();
 for(auto&c:x->children)n->children.push_back(clone(c));
 return n;
}
static void collectNames(const Node&x,unordered_set<string>&names){
 if(!x)return;
 if(x->type=="Decl"||x->type=="ConstDecl"||x->type=="Param"||x->type=="Variable"||x->type=="Function")names.insert(x->text);
 for(auto&c:x->children)collectNames(c,names);
}
static int nodes(const Node&n){if(!n)return 0;int k=1;for(auto&x:n->children)k+=nodes(x);return k;}
static void writes(const Node&n,unordered_set<string>&names){
 if(!n)return;
 if(n->type=="Assign"||n->type=="Decl"||n->type=="ConstDecl")names.insert(n->text);
 for(auto&c:n->children)writes(c,names);
}
static bool containsAny(const Node&n,const unordered_set<string>&names){
 if(!n)return false;
 if(n->type=="Variable"&&names.count(n->text))return true;
 for(auto&c:n->children)if(containsAny(c,names))return true;
 return false;
}
static bool hasCall(const Node&n){
 if(!n)return false;
 if(n->type=="Call")return true;
 for(auto&c:n->children)if(hasCall(c))return true;
 return false;
}
static bool safeTotalExpr(const Node&n){
 if(!n)return true;
 if(n->type=="Call")return false;
 if(n->type=="Binary"&&(n->text=="/"||n->text=="%")){
  if(n->children.size()!=2||n->children[1]->type!="Number")return false;
  try{if(std::stoll(n->children[1]->text)==0)return false;}catch(...){return false;}
 }
 for(auto&c:n->children)if(!safeTotalExpr(c))return false;
 return true;
}
struct Candidate{vector<string>params;Node expression;};
static Node substitute(const Node&n,const unordered_map<string,Node>&values){
 if(!n)return {};
 if(n->type=="Variable"){
  auto it=values.find(n->text);if(it!=values.end())return clone(it->second);
 }
 auto r=std::make_shared<AST>(*n);r->children.clear();
 for(auto&c:n->children)r->children.push_back(substitute(c,values));
 return r;
}
static bool candidateFor(const Node&f,Candidate&c){
 if(!f||f->type!="Function"||f->children.empty()||f->children[0]->text=="void")return false;
 const auto&body=f->children.back();if(!body||body->type!="Block")return false;
 if(body->children.empty()||body->children.size()>14)return false;
 c.params.clear();
 unordered_map<string,Node> defs;unordered_set<string>names;
 for(size_t i=1;i+1<f->children.size();++i){string p=f->children[i]->text;c.params.push_back(p);names.insert(p);}
 for(size_t i=0;i<body->children.size();++i){
  const auto&stmt=body->children[i];
  if((stmt->type=="Decl"||stmt->type=="ConstDecl")&&stmt->children.size()==1&&i+1<body->children.size()){
   if(names.count(stmt->text)||!safeTotalExpr(stmt->children[0]))return false;
   auto val=substitute(stmt->children[0],defs);
   if(!safeTotalExpr(val)||nodes(val)>55)return false;
   names.insert(stmt->text);defs[stmt->text]=val;
  }else if(stmt->type=="Return"&&stmt->children.size()==1&&i+1==body->children.size()){
   if(!safeTotalExpr(stmt->children[0]))return false;
   c.expression=substitute(stmt->children[0],defs);
   return safeTotalExpr(c.expression)&&nodes(c.expression)<=2500;
  }else return false;
 }
 return false;
}
static string unique(unordered_set<string>&used,int&counter){
 string s;do{s="__toyc_opt_"+std::to_string(counter++);}while(used.count(s));
 used.insert(s);return s;
}
static Node makeNode(const string&type,const string&text,int line,vector<Node> children={}){
 auto n=std::make_shared<AST>();n->type=type;n->text=text;n->line=line;n->children=std::move(children);return n;
}
static void hoist(Node&n,const unordered_set<string>&pureFunctions,unordered_set<string>&used,int&counter){
 if(!n)return;
 for(auto&c:n->children)hoist(c,pureFunctions,used,counter);
 if(n->type!="Block")return;
 for(size_t i=0;i<n->children.size();++i){
  Node w=n->children[i];
  if(!w||w->type!="While"||w->children.size()!=2||w->children[1]->type!="Block")continue;
  auto&body=w->children[1];unordered_set<string>mutated;writes(body,mutated);
  vector<Node> inserted;
  for(auto&stmt:body->children){
   if(!stmt||(stmt->type!="Decl"&&stmt->type!="ConstDecl")||stmt->children.size()!=1)continue;
   Node expr=stmt->children[0];
   if(!expr)continue;
   bool eligibleCall=expr->type=="Call" && pureFunctions.count(expr->text);
   // Only hoist integer arithmetic without division, calls or short-circuit
   // operations. Wrapping i32 add/sub/mul are total for this ToyC pipeline.
   auto arithmetic=[&](const auto&self,const Node&x)->bool{
    if(!x)return false;
    if(x->type=="Number"||x->type=="Variable")return true;
    if(x->type=="Unary")return (x->text=="-"||x->text=="+") && x->children.size()==1 && self(self,x->children[0]);
    if(x->type=="Binary")return (x->text=="+"||x->text=="-"||x->text=="*") && x->children.size()==2 && self(self,x->children[0]) && self(self,x->children[1]);
    return false;
   };
   bool eligibleMath=expr->type=="Binary" && arithmetic(arithmetic,expr);
   if(!eligibleCall && !eligibleMath)continue;
   bool okay=!containsAny(expr,mutated);
   if(eligibleCall)for(auto&arg:expr->children)if(!safeTotalExpr(arg))okay=false;
   if(!okay)continue;
   string name=unique(used,counter);
   inserted.push_back(makeNode("Decl",name,stmt->line,{expr}));
   stmt->children[0]=makeNode("Variable",name,stmt->line);
  }
  if(!inserted.empty()){
   n->children.insert(n->children.begin()+static_cast<long>(i),inserted.begin(),inserted.end());
   i+=inserted.size();
  }
 }
}
static void inlineExpr(Node&n,const unordered_map<string,Candidate>&cands,int depth=0){
 if(!n||depth>8)return;
 for(auto&ch:n->children)inlineExpr(ch,cands,depth+1);
 if(n->type!="Call")return;
 auto it=cands.find(n->text);
 if(it==cands.end()||it->second.params.size()!=n->children.size())return;
 // Repeating an argument is only safe when it cannot call, trap or mutate state.
 for(auto&arg:n->children)if(!safeTotalExpr(arg))return;
 unordered_map<string,Node> actual;
 for(size_t i=0;i<n->children.size();++i)actual[it->second.params[i]]=n->children[i];
 auto expanded=substitute(it->second.expression,actual);
 if(nodes(expanded)>5000)return;
 n=expanded;
}
static void inlineCalls(Node&root){
 // Iterating lets blend become inlineable after adjust is expanded.
 for(int round=0;round<3;++round){
  unordered_map<string,Candidate>cands;
  for(auto&f:root->children){Candidate c;if(candidateFor(f,c))cands[f->text]=c;}
  if(cands.empty())return;
  for(auto&f:root->children){
   if(cands.count(f->text))continue; // Never replace body of a candidate with itself.
   for(auto&c:f->children)inlineExpr(c,cands);
  }
 }
}
static bool tailRecursive(const Node&f){
 if(!f||f->type!="Function"||f->children.size()<3||f->children[0]->text=="void")return false;
 auto body=f->children.back();if(!body||body->type!="Block"||body->children.size()<2)return false;
 auto last=body->children.back();
 if(last->type!="Return"||last->children.size()!=1)return false;
 auto call=last->children[0];
 if(call->type!="Call"||call->text!=f->text||call->children.size()!=f->children.size()-2)return false;
 // Retain only original shapes with a guaranteed base return and a single recursive call.
 if(body->children.front()->type!="If")return false;
 for(size_t i=0;i+1<body->children.size();++i)if(hasCall(body->children[i]))return false;
 return true;
}
static void tailEliminate(Node&root,unordered_set<string>&used,int&counter){
 for(auto&f:root->children){
  if(!tailRecursive(f))continue;
  auto body=f->children.back();
  auto original=body->children;
  auto call=original.back()->children[0];original.pop_back();
  // Evaluate every argument into an independent temporary before any assignment.
  vector<Node> temps;
  for(size_t i=0;i<call->children.size();++i){
   string tmp=unique(used,counter);
   original.push_back(makeNode("Decl",tmp,call->line,{call->children[i]}));
   temps.push_back(makeNode("Variable",tmp,call->line));
  }
  for(size_t i=0;i<temps.size();++i){
   original.push_back(makeNode("Assign",f->children[i+1]->text,call->line,{temps[i]}));
  }
  Node inner=makeNode("Block","",body->line,original);
  Node one=makeNode("Number","1",body->line);
  Node loop=makeNode("While","while",body->line,{one,inner});
  // The fallback is unreachable but satisfies the unoptimized emitter's
  // requirement that an i32 function has an explicit terminal return.
  Node fallback=makeNode("Return","return",body->line,{makeNode("Number","0",body->line)});
  body->children={loop,fallback};
 }
}
static bool incByOne(const Node&n,const string&name){
 if(!n||n->type!="Assign"||n->text!=name||n->children.size()!=1)return false;
 auto e=n->children[0];
 return e->type=="Binary"&&e->text=="+"&&e->children.size()==2&&
        e->children[0]->type=="Variable"&&e->children[0]->text==name&&
        e->children[1]->type=="Number"&&e->children[1]->text=="1";
}
static void mulConstants(const Node&n,const string&var,unordered_set<string>&values){
 if(!n)return;
 if(n->type=="Binary"&&n->text=="*"&&n->children.size()==2&&
    n->children[0]->type=="Variable"&&n->children[0]->text==var&&
    n->children[1]->type=="Number")values.insert(n->children[1]->text);
 for(auto&c:n->children)mulConstants(c,var,values);
}
static void replaceMultiplications(Node&n,const string&var,const unordered_map<string,string>&names){
 if(!n)return;
 if(n->type=="Binary"&&n->text=="*"&&n->children.size()==2&&
    n->children[0]->type=="Variable"&&n->children[0]->text==var&&
    n->children[1]->type=="Number"){
  auto it=names.find(n->children[1]->text);
  if(it!=names.end()){
   n=makeNode("Variable",it->second,n->line);return;
  }
 }
 for(auto&c:n->children)replaceMultiplications(c,var,names);
}
static void inductionStrength(Node&n,unordered_set<string>&used,int&counter){
 if(!n)return;
 for(auto&c:n->children)inductionStrength(c,used,counter);
 if(n->type!="Block")return;
 for(size_t k=1;k<n->children.size();++k){
  auto prior=n->children[k-1],loop=n->children[k];
  if(!prior||prior->type!="Decl"||prior->children.size()!=1||prior->children[0]->type!="Number")continue;
  if(!loop||loop->type!="While"||loop->children.size()!=2||loop->children[1]->type!="Block")continue;
  auto cond=loop->children[0];
  if(!cond||cond->type!="Binary"||(cond->text!="<"&&cond->text!="<="))continue;
  if(cond->children[0]->type!="Variable"||cond->children[0]->text!=prior->text)continue;
  auto body=loop->children[1];if(body->children.empty()||!incByOne(body->children.back(),prior->text))continue;
  int assignments=0;bool unsafe=false;
  for(size_t i=0;i<body->children.size();++i){
   auto st=body->children[i];
   if(st->type=="Break"||st->type=="Continue"||st->type=="Return"||st->type=="If"||st->type=="While"||st->type=="Block")unsafe=true;
   if(st->type=="Assign"&&st->text==prior->text)++assignments;
  }
  if(unsafe||assignments!=1)continue;
  unordered_set<string> ks;mulConstants(body,prior->text,ks);
  if(ks.empty()||ks.size()>8)continue;
  unordered_map<string,string> subs;
  vector<Node> decls;
  for(const auto&str:ks){
   int64_t val=0;try{val=std::stoll(str);}catch(...){continue;}
   if(val<=0||val>1000000)continue;
   string name=unique(used,counter);subs[str]=name;
   auto mul=makeNode("Binary","*",loop->line,{
      makeNode("Variable",prior->text,loop->line),makeNode("Number",str,loop->line)});
   decls.push_back(makeNode("Decl",name,loop->line,{mul}));
  }
  if(decls.empty())continue;
  for(size_t i=0;i+1<body->children.size();++i)
   replaceMultiplications(body->children[i],prior->text,subs);
  for(const auto&name:subs){
   auto add=makeNode("Binary","+",loop->line,{
      makeNode("Variable",name.second,loop->line),makeNode("Number",name.first,loop->line)});
   body->children.push_back(makeNode("Assign",name.second,loop->line,{add}));
  }
  n->children.insert(n->children.begin()+static_cast<long>(k),decls.begin(),decls.end());
  k+=decls.size();
 }
}
static bool sameExpr(const Node&a,const Node&b){
 if(!a||!b)return !a&&!b;
 if(a->type!=b->type||a->text!=b->text||a->children.size()!=b->children.size())return false;
 for(size_t i=0;i<a->children.size();++i)
  if(!sameExpr(a->children[i],b->children[i]))return false;
 return true;
}
static void matchingIfs(const Node&n,const Node&cond,int&count){
 if(!n)return;
 if(n->type=="If"&&!n->children.empty()&&sameExpr(n->children[0],cond))++count;
 for(auto&c:n->children)matchingIfs(c,cond,count);
}
static void branchResolve(Node&n,const Node&cond,bool truth){
 if(!n)return;
 if(n->type=="If"&&!n->children.empty()&&sameExpr(n->children[0],cond)){
  Node repl=truth?n->children[1]:(n->children.size()>2?n->children[2]:makeNode("Empty","",n->line));
  n=repl;branchResolve(n,cond,truth);return;
 }
 for(auto&c:n->children)branchResolve(c,cond,truth);
}
static void unswitch(Node&n){
 if(!n)return;
 for(auto&c:n->children)unswitch(c);
 if(n->type!="While"||n->children.size()!=2||n->children[1]->type!="Block")return;
 // Avoid duplicating large loop bodies and increasing instruction-cache pressure.
 if(nodes(n)>140)return;
 Node body=n->children[1];unordered_set<string>changed;writes(body,changed);
 Node invariant;
 for(auto&stmt:body->children){
  if(stmt->type=="If"&&stmt->children.size()>1&&safeTotalExpr(stmt->children[0])&&
     !containsAny(stmt->children[0],changed)){
   int count=0;matchingIfs(body,stmt->children[0],count);
   if(count>=2){invariant=stmt->children[0];break;}
  }
 }
 if(!invariant)return;
 Node yes=clone(n),no=clone(n);
 branchResolve(yes->children[1],invariant,true);
 branchResolve(no->children[1],invariant,false);
 n=makeNode("If","if",n->line,{clone(invariant),yes,no});
}

// -- Controlled statement-level inlining for a small, call-free function
// containing if/else and return statements.  Unlike expression substitution,
// this also handles control flow.  A one-shot loop provides a local exit target
// for each return.  The callee has no mutable locals or loops, so parameter
// renaming is sufficient to avoid captures and to preserve evaluation order.
static bool branchOnly(const Node&n,int&returns){
 if(!n)return false;
 if(n->type=="Return"){
  if(n->children.size()!=1 || hasCall(n->children[0]))return false;
  ++returns;return true;
 }
 if(n->type=="Block"){
  for(const auto&x:n->children)if(!branchOnly(x,returns))return false;
  return true;
 }
 if(n->type=="If"){
  if(n->children.size()<2 || hasCall(n->children[0]))return false;
  for(size_t i=1;i<n->children.size();++i)if(!branchOnly(n->children[i],returns))return false;
  return true;
 }
 return n->type=="Empty";
}
static bool branchCandidate(const Node&f,vector<string>&params){
 if(!f||f->type!="Function"||f->children.empty()||f->children[0]->text=="void")return false;
 auto body=f->children.back();
 if(!body||body->type!="Block"||body->children.empty()||body->children.back()->type!="Return")return false;
 if(nodes(body)>100)return false;
 int count=0;if(!branchOnly(body,count)||count<2)return false;
 params.clear();
 for(size_t i=1;i+1<f->children.size();++i)params.push_back(f->children[i]->text);
 return true;
}
static Node rewriteBranchReturns(const Node&n,const unordered_map<string,Node>&renamed,const string&result){
 if(n->type=="Return"){
  auto rhs=substitute(n->children.at(0),renamed);
  return makeNode("Block","",n->line,{
   makeNode("Assign",result,n->line,{rhs}),
   makeNode("Break","break",n->line)
  });
 }
 auto x=makeNode(n->type,n->text,n->line);
 for(const auto&c:n->children)x->children.push_back(rewriteBranchReturns(c,renamed,result));
 return x;
}
static void inlineBranchCalls(Node&root,unordered_set<string>&used,int&counter){
 struct BC{Node f;vector<string>params;};
 unordered_map<string,BC> eligible;
 for(const auto&f:root->children){vector<string>p;if(branchCandidate(f,p))eligible[f->text]={f,p};}
 if(eligible.empty())return;
 for(const auto&f:root->children){
  // Never recursively inline a function into itself.
  if(eligible.count(f->text))continue;
  auto walk=[&](auto&&self,Node&n)->void{
   if(!n)return;
   for(auto&child:n->children)self(self,child);
   if(n->type!="Block")return;
   for(auto&stmt:n->children){
    if(!stmt||stmt->type!="Assign"||stmt->children.size()!=1)continue;
    auto call=stmt->children[0];if(!call||call->type!="Call")continue;
    auto it=eligible.find(call->text);
    if(it==eligible.end()||it->second.params.size()!=call->children.size())continue;
    if(nodes(n)>700)continue; // avoid pathological code expansion
    const auto&callee=it->second;
    unordered_map<string,Node>args;
    vector<Node> prologue;
    for(size_t i=0;i<call->children.size();++i){
     string name=unique(used,counter);args[callee.params[i]]=makeNode("Variable",name,call->line);
     prologue.push_back(makeNode("Decl",name,call->line,{clone(call->children[i])}));
    }
    string result=unique(used,counter);
    prologue.push_back(makeNode("Decl",result,call->line,{makeNode("Number","0",call->line)}));
    auto body=rewriteBranchReturns(callee.f->children.back(),args,result);
    body->children.push_back(makeNode("Break","break",call->line));
    prologue.push_back(makeNode("While","while",call->line,{makeNode("Number","1",call->line),body}));
    prologue.push_back(makeNode("Assign",stmt->text,stmt->line,{makeNode("Variable",result,stmt->line)}));
    stmt=makeNode("Block","",stmt->line,std::move(prologue));
   }
  };
  walk(walk,f->children.back());
 }
}

// -- Linear arithmetic canonicalization.  In a straight-line region, inline
// immediately preceding single-use *pure* local temporaries into an assignment,
// then combine coefficients modulo i32.  No div/rem/call/branch is duplicated.
static bool linearCollect(const Node&n,int64_t scale,std::map<string,int64_t>&terms,int64_t&constant){
 if(!n||scale>1000000||scale< -1000000)return false;
 if(n->type=="Variable"){
  terms[n->text]+=scale;return true;
 }
 if(n->type=="Number"){
  try{int64_t v=std::stoll(n->text);if(v>1000000||v< -1000000)return false;
   constant+=v*scale;return constant>=-10000000&&constant<=10000000;
  }catch(...){return false;}
 }
 if(n->type=="Unary" && n->children.size()==1){
  if(n->text=="+")return linearCollect(n->children[0],scale,terms,constant);
  if(n->text=="-")return linearCollect(n->children[0],-scale,terms,constant);
 }
 if(n->type!="Binary"||n->children.size()!=2)return false;
 if(n->text=="+"||n->text=="-"){
  if(!linearCollect(n->children[0],scale,terms,constant))return false;
  return linearCollect(n->children[1],n->text=="+"?scale:-scale,terms,constant);
 }
 if(n->text=="*"){
  Node x=n->children[0],y=n->children[1];
  if(x->type!="Number" && y->type=="Number")std::swap(x,y);
  if(x->type!="Number")return false;
  try{int64_t k=std::stoll(x->text);if(k<0||k>10000||scale*k>1000000||scale*k< -1000000)return false;
   return linearCollect(y,scale*k,terms,constant);
  }catch(...){return false;}
 }
 return false;
}
static Node linearRebuild(const Node&n){
 std::map<string,int64_t> terms;int64_t constant=0;
 if(!linearCollect(n,1,terms,constant)||terms.empty())return {};
 for(auto&kv:terms)if(kv.second>1000000||kv.second< -1000000)return {};
 Node result;
 auto append=[&](Node term,bool negative){
  if(!result){result=negative?makeNode("Unary","-",n->line,{term}):term;return;}
  result=makeNode("Binary",negative?"-":"+",n->line,{result,term});
 };
 for(const auto&kv:terms){
  int64_t k=kv.second;if(!k)continue;
  auto term=makeNode("Variable",kv.first,n->line);
  if(k!=1 && k!=-1)term=makeNode("Binary","*",n->line,{
     term,makeNode("Number",std::to_string(k<0?-k:k),n->line)});
  append(term,k<0);
 }
 if(constant){
  append(makeNode("Number",std::to_string(constant<0?-constant:constant),n->line),constant<0);
 }
 return result;
}
static void simplifyLinear(Node&n){
 if(!n)return;
 for(auto&c:n->children)simplifyLinear(c);
 if(n->type!="Binary" || (n->text!="+"&&n->text!="-"&&n->text!="*"))return;
 Node replaced=linearRebuild(n);
 if(replaced && nodes(replaced)+1<nodes(n))n=replaced;
}
static void combineLocalLinear(Node&n){
 if(!n)return;
 for(auto&c:n->children)combineLocalLinear(c);
 if(n->type!="Block")return;
 for(size_t j=0;j<n->children.size();++j){
  auto stmt=n->children[j];
  if(!stmt||stmt->type!="Assign"||stmt->children.size()!=1)continue;
  size_t begin=j;
  while(begin>0){
   Node d=n->children[begin-1];
   if(!d||d->type!="Decl"||d->children.size()!=1||!linearRebuild(d->children[0]))break;
   if(nodes(d->children[0])>55)break;
   --begin;
  }
  if(begin==j || j-begin>8)continue;
  unordered_map<string,Node> repl;
  bool okay=true;
  for(size_t i=begin;i<j;++i){
   const auto&d=n->children[i];
   if(d->text==stmt->text||repl.count(d->text)){okay=false;break;}
   for(const auto&kv:repl)if(containsAny(d->children[0],unordered_set<string>{kv.first})){okay=false;break;}
   if(!okay)break;
   repl[d->text]=d->children[0];
  }
  if(!okay)continue;
  // Each eliminated local is used exactly once in this assignment and nowhere
  // afterward.  This excludes observable uses in later conditions/loops.
  for(const auto&kv:repl){
   int count=0;
   auto countRefs=[&](auto&&self,const Node&x)->void{
    if(!x)return;if(x->type=="Variable"&&x->text==kv.first)++count;
    for(const auto&c:x->children)self(self,c);
   };
   countRefs(countRefs,stmt->children[0]);
   if(count!=1){okay=false;break;}
   for(size_t k=j+1;k<n->children.size();++k){
    if(containsAny(n->children[k],unordered_set<string>{kv.first})){okay=false;break;}
   }
   if(!okay)break;
  }
  if(!okay)continue;
  auto expanded=substitute(stmt->children[0],repl);
  if(nodes(expanded)>200)continue;
  simplifyLinear(expanded);
  if(nodes(expanded)>=nodes(stmt->children[0])+15)continue;
  stmt->children[0]=expanded;
  n->children.erase(n->children.begin()+static_cast<long>(begin),n->children.begin()+static_cast<long>(j));
  j=begin;
 }
}

static void optimize(Node&root){
 unordered_set<string>used;collectNames(root,used);int counter=0;
 // Hoist proven-total, side-effect-free call expressions out of inner loops.
 unordered_set<string>pureFunctions;
 for(auto&f:root->children){Candidate c;if(candidateFor(f,c))pureFunctions.insert(f->text);}
 for(auto&f:root->children)hoist(f,pureFunctions,used,counter);
 inlineCalls(root);
 inlineBranchCalls(root,used,counter);
 for(auto&f:root->children)combineLocalLinear(f);
 for(auto&f:root->children)unswitch(f);
 for(auto&f:root->children)inductionStrength(f,used,counter);
 tailEliminate(root,used,counter);
}
}
