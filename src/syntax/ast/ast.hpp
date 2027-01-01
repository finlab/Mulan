// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      the source-shaped AST produced by the parser and its stable arena
// not:       resolved names/types (HIR) or grammar policy (syntax/parse)
// pass:      syntax
// concept:   AST

#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "base/id.hpp"
#include "syntax/lex/token.hpp"
#include "syntax/operator.hpp"

namespace muc::ast {

using UnaryOp = muc::UnaryOp;
using BinaryOp = muc::BinaryOp;

enum class NodeKind : std::uint8_t {
  NamedType,
  GenericType,
  Constraint,
  FunctionType,
  PointerType,
  ArrayType,

  IntLiteral,
  FloatLiteral,
  CharLiteral,
  StringLiteral,
  FString,
  BoolLiteral,
  NullLiteral,
  Identifier,
  TypeName,
  BindingRefExpr,
  RangePatternExpr,
  TypePatternExpr,
  This,
  Paren,
  Unary,
  Binary,
  IfExpr,
  Call,
  Field,
  Index,
  Cast,
  Question,
  Is,
  ArrayLiteral,
  NamedInit,
  SizeofType,
  SizeofExpr,
  TypeofType,
  TypeofExpr,
  MatchExpr,
  UnsafeValueExpr,
  Offsetof,

  Block,
  Return,
  ExprStmt,
  DeclStmt,
  EmptyStmt,
  IfStmt,
  WhileStmt,
  ForStmt,
  ForInStmt,
  BreakStmt,
  ContinueStmt,
  AssignStmt,
  UnsafeStmt,
  LockStmt,
  MatchStmt,
  TryStmt,
  ThrowStmt,
  ParaStmt,
  ParaExpr,
  ParaForExpr,
  LambdaExpr,
  New,

  FuncDecl,
  ExternVarDecl,
  GlobalConstDecl,
  GlobalVarDecl,
  ExtendDecl,
  ExportVarDecl,
  StructDecl,
  EnumDecl,
  UnionDecl,
  VariantDecl,
  InterfaceDecl,
  TypeAliasDecl,
};

// Nodes are owned by Program and never copied; passes use the stable addresses the arena hands
// out. `kind` is explicit so HIR lowering switches on it instead of relying on RTTI.
struct Node {
  NodeKind kind;
  Span span;

  virtual ~Node() = default;

 protected:
  Node(NodeKind kind, Span span) : kind(kind), span(span) {}
};

enum class Visibility : std::uint8_t { None, Public, Private, Internal };

enum class ParamMode : std::uint8_t { Value, Ref, ConstRef, Move, Const };

enum class AssignOp : std::uint8_t {
  Assign,
  Add,
  Subtract,
  Multiply,
  Divide,
  Remainder,
  ShiftLeft,
  ShiftRight,
  BitAnd,
  BitOr,
  BitXor,
};

// ---------------------------------------------------------------------------- types

struct TypeExpr;

struct ConstraintExpr final : Node {
  enum class Kind : std::uint8_t { Atom, And, Or };
  ConstraintExpr(Span span, Kind kind, TypeExpr* atom, ConstraintExpr* lhs,
                 ConstraintExpr* rhs)
      : Node(NodeKind::Constraint, span),
        kind(kind),
        atom(atom),
        lhs(lhs),
        rhs(rhs) {}
  Kind kind = Kind::Atom;
  TypeExpr* atom = nullptr;
  ConstraintExpr* lhs = nullptr;
  ConstraintExpr* rhs = nullptr;
  InternedString predicate;        // set for `pred(T)` atoms
  TypeExpr* predicate_arg = nullptr;
};

struct TypeExpr : Node {
  bool is_const = false;   // `const T`
  bool is_weak = false;    // `weak T`

 protected:
  TypeExpr(NodeKind kind, Span span) : Node(kind, span) {}
};

struct Expr;

struct NamedType final : TypeExpr {
  NamedType(Span span, InternedString name, bool builtin)
      : TypeExpr(NodeKind::NamedType, span), name(name), builtin(builtin) {}
  InternedString name;
  bool builtin = false;
};

struct GenericType final : TypeExpr {
  GenericType(Span span, InternedString name, std::vector<TypeExpr*> args)
      : TypeExpr(NodeKind::GenericType, span), name(name), args(std::move(args)) {}
  InternedString name;
  std::vector<TypeExpr*> args;
  // Value arguments (`Buf<3>`, S10.3.R10): positional with `args`; the other slot is null.
  std::vector<Expr*> value_args;
  // Extend-target declaration parameters: true when the parallel argument is `N: isize`.
  std::vector<bool> value_param_flags;
};

struct FunctionType final : TypeExpr {
  FunctionType(Span span, std::vector<TypeExpr*> params, TypeExpr* return_type,
               bool is_unsafe = false, bool is_noexcept = false,
               bool is_delegate = false, std::vector<ParamMode> param_modes = {})
      : TypeExpr(NodeKind::FunctionType, span),
        params(std::move(params)),
        return_type(return_type),
        is_unsafe(is_unsafe),
        is_noexcept(is_noexcept),
        is_delegate(is_delegate),
        param_modes(std::move(param_modes)) {}
  std::vector<TypeExpr*> params;
  TypeExpr* return_type = nullptr;
  bool is_unsafe = false;
  bool is_noexcept = false;
  bool is_delegate = false;
  std::vector<ParamMode> param_modes;  // parallel to params; Value when omitted
};

struct PointerType final : TypeExpr {
  PointerType(Span span, TypeExpr* element)
      : TypeExpr(NodeKind::PointerType, span), element(element) {}
  TypeExpr* element = nullptr;
};

struct ArrayType final : TypeExpr {
  ArrayType(Span span, TypeExpr* element, Node* length, std::uint32_t rank = 1)
      : TypeExpr(NodeKind::ArrayType, span), element(element), length(length), rank(rank) {}
  TypeExpr* element = nullptr;
  Node* length = nullptr;  // nullptr for `[]` / `[,]` / `[,,]`
  std::uint32_t rank = 1;  // dynamic arrays: number of dimensions (`T[,]` = 2)
};

// ---------------------------------------------------------------------------- expressions

struct Expr : Node {
 protected:
  Expr(NodeKind kind, Span span) : Node(kind, span) {}
};

struct IntLiteral final : Expr {
  IntLiteral(Span span, std::uint64_t value, std::string_view text, IntSuffix suffix)
      : Expr(NodeKind::IntLiteral, span), value(value), text(text), suffix(suffix) {}
  std::uint64_t value = 0;
  std::string_view text;  // as written, including suffix
  IntSuffix suffix = IntSuffix::None;
};

struct FloatLiteral final : Expr {
  FloatLiteral(Span span, double value, std::string_view text, bool is_float32)
      : Expr(NodeKind::FloatLiteral, span), value(value), text(text), is_float32(is_float32) {}
  double value = 0.0;
  std::string_view text;
  bool is_float32 = false;
};

struct CharLiteral final : Expr {
  CharLiteral(Span span, std::uint8_t value)
      : Expr(NodeKind::CharLiteral, span), value(value) {}
  std::uint8_t value = 0;
};

struct StringLiteral final : Expr {
  StringLiteral(Span span, std::string_view text, StringPrefix prefix, bool block,
                bool invalid_escape = false)
      : Expr(NodeKind::StringLiteral, span),
        text(text),
        prefix(prefix),
        block(block),
        invalid_escape(invalid_escape) {}
  std::string_view text;  // as written, including the delimiters
  StringPrefix prefix = StringPrefix::None;
  bool block = false;
  // The lexer already diagnosed an invalid escape in this literal.
  bool invalid_escape = false;
};

struct FStringPart {
  bool is_expression = false;
  std::string text;    // decoded literal text for non-expression parts
  Expr* expression = nullptr;
  std::string format;  // text after ':' in `{expr:format}`
};

struct FString final : Expr {
  FString(Span span, std::vector<FStringPart> parts)
      : Expr(NodeKind::FString, span), parts(std::move(parts)) {}
  std::vector<FStringPart> parts;
};

struct BoolLiteral final : Expr {
  BoolLiteral(Span span, bool value) : Expr(NodeKind::BoolLiteral, span), value(value) {}
  bool value = false;
};

struct NullLiteral final : Expr {
  explicit NullLiteral(Span span) : Expr(NodeKind::NullLiteral, span) {}
};

struct IdentifierExpr final : Expr {
  IdentifierExpr(Span span, InternedString name)
      : Expr(NodeKind::Identifier, span), name(name) {}
  InternedString name;
};

struct ThisExpr final : Expr {
  explicit ThisExpr(Span span) : Expr(NodeKind::This, span) {}
};

struct ParenExpr final : Expr {
  ParenExpr(Span span, Expr* inner) : Expr(NodeKind::Paren, span), inner(inner) {}
  Expr* inner = nullptr;
};

struct UnaryExpr final : Expr {
  UnaryExpr(Span span, UnaryOp op, Expr* operand)
      : Expr(NodeKind::Unary, span), op(op), operand(operand) {}
  UnaryOp op = UnaryOp::Positive;
  Expr* operand = nullptr;
  // Compiler-synthesized `*p` for an `unsafe promote` pointer receiver: the declaration's
  // author assertion replaces the source-level unsafe block (03 S03.2.R03.13).
  bool is_promoted_deref = false;
};

struct BinaryExpr final : Expr {
  BinaryExpr(Span span, BinaryOp op, Expr* lhs, Expr* rhs)
      : Expr(NodeKind::Binary, span), op(op), lhs(lhs), rhs(rhs) {}
  // Consecutive binary levels. The parser constructs these chains iteratively.
  std::uint32_t chain_depth = 1;
  BinaryOp op = BinaryOp::Add;
  Expr* lhs = nullptr;
  Expr* rhs = nullptr;
};

// `if cond { ... } else { ... }` value form; `else if` chains through `else_if`.
// Only accepted in the whitelisted positions of 04 S04.1.R04.
struct BlockStmt;
struct IfExpr final : Expr {
  IfExpr(Span span, Expr* condition, BlockStmt* then_branch, IfExpr* else_if,
         BlockStmt* else_branch)
      : Expr(NodeKind::IfExpr, span),
        condition(condition),
        then_branch(then_branch),
        else_if(else_if),
        else_branch(else_branch) {}
  Expr* condition = nullptr;
  BlockStmt* then_branch = nullptr;
  IfExpr* else_if = nullptr;       // `else if ...`
  BlockStmt* else_branch = nullptr;  // final `else { ... }`
};

struct CallExpr final : Expr {
  CallExpr(Span span, Expr* callee, std::vector<Expr*> args)
      : Expr(NodeKind::Call, span), callee(callee), args(std::move(args)) {}
  Expr* callee = nullptr;
  std::vector<Expr*> args;
  std::vector<InternedString> arg_names;  // invalid entries are positional arguments
  std::vector<TypeExpr*> type_args;  // explicit generic arguments `f<T>(...)`
  // Parallel to type_args: `f<3>` / `x.m<N>(...)` value arguments (S10.4.R05).
  std::vector<Expr*> value_args;
};

struct NewExpr final : Expr {
  NewExpr(Span span, TypeExpr* type, std::vector<Expr*> args,
          std::vector<InternedString> arg_names)
      : Expr(NodeKind::New, span),
        type(type),
        args(std::move(args)),
        arg_names(std::move(arg_names)) {}
  TypeExpr* type = nullptr;
  std::vector<Expr*> args;
  std::vector<InternedString> arg_names;
  // `new T[m]` / `new T[m,n]` / `new T[m,n,k]`: dimension lengths, outermost first; empty
  // for a class construction.
  std::vector<Expr*> array_lengths;
};

struct TypeNameExpr final : Expr {
  TypeNameExpr(Span span, TypeExpr* type)
      : Expr(NodeKind::TypeName, span), type(type) {}
  TypeExpr* type = nullptr;
};

struct FieldExpr final : Expr {
  FieldExpr(Span span, Expr* base, InternedString field, bool arrow)
      : Expr(NodeKind::Field, span), base(base), field(field), arrow(arrow) {}
  Expr* base = nullptr;
  InternedString field;
  bool arrow = false;
  // Compiler-synthesized `w.field` for a promote call: the promote declaration in the
  // container grants access even when the container's field itself is private.
  bool is_promote_source = false;
};

struct IndexExpr final : Expr {
  IndexExpr(Span span, Expr* base, Expr* index)
      : Expr(NodeKind::Index, span), base(base), index(index) {}
  Expr* base = nullptr;
  Expr* index = nullptr;
  // Additional comma-separated indices for `a[i, j]`; empty for a single index.
  std::vector<Expr*> extra_indices;
};

struct BindingRefExpr final : Expr {
  BindingRefExpr(Span span, InternedString name, bool is_const_ref)
      : Expr(NodeKind::BindingRefExpr, span), name(name), is_const_ref(is_const_ref) {}
  InternedString name;
  bool is_const_ref = false;
};

struct RangePatternExpr final : Expr {
  RangePatternExpr(Span span, Expr* begin, Expr* end, bool inclusive)
      : Expr(NodeKind::RangePatternExpr, span),
        begin(begin),
        end(end),
        inclusive(inclusive) {}
  Expr* begin = nullptr;
  Expr* end = nullptr;
  bool inclusive = false;
};

struct TypePatternExpr final : Expr {
  TypePatternExpr(Span span, TypeExpr* type, InternedString binding)
      : Expr(NodeKind::TypePatternExpr, span), type(type), binding(binding) {}
  TypeExpr* type = nullptr;
  InternedString binding;  // invalid for `Type _`
};

struct CastExpr final : Expr {
  CastExpr(Span span, Expr* value, TypeExpr* type)
      : Expr(NodeKind::Cast, span), value(value), type(type) {}
  Expr* value = nullptr;
  TypeExpr* type = nullptr;
};

struct IsExpr final : Expr {
  IsExpr(Span span, Expr* value, TypeExpr* type)
      : Expr(NodeKind::Is, span), value(value), type(type) {}
  Expr* value = nullptr;
  TypeExpr* type = nullptr;
  // `is Some(x)` / `is C c` bindings (S05.2); only valid in an if condition.
  std::vector<InternedString> bindings;
};

struct QuestionExpr final : Expr {
  QuestionExpr(Span span, Expr* value) : Expr(NodeKind::Question, span), value(value) {}
  Expr* value = nullptr;
};

struct ArrayLiteralExpr final : Expr {
  ArrayLiteralExpr(Span span, std::vector<Expr*> elements, bool bracketed = false)
      : Expr(NodeKind::ArrayLiteral, span), elements(std::move(elements)),
        bracketed(bracketed) {}
  std::vector<Expr*> elements;
  // `[...]` array-literal syntax vs `{...}` aggregate initializer syntax.
  bool bracketed = false;
};

// `{ name = value }`: selects a union member in an aggregate initializer (S03.4.R02.3).
struct NamedInitExpr final : Expr {
  NamedInitExpr(Span span, InternedString name, Expr* value)
      : Expr(NodeKind::NamedInit, span), name(name), value(value) {}
  InternedString name;
  Expr* value = nullptr;
};

// `sizeof(T)` / `alignof(T)`.
struct SizeofTypeExpr final : Expr {
  SizeofTypeExpr(Span span, bool is_alignof, TypeExpr* type)
      : Expr(NodeKind::SizeofType, span), is_alignof(is_alignof), type(type) {}
  bool is_alignof = false;
  TypeExpr* type = nullptr;
};

// `sizeof(expr)` / `sizeof expr` / `alignof(expr)`; the operand is not evaluated.
struct SizeofExpr final : Expr {
  SizeofExpr(Span span, bool is_alignof, Expr* operand)
      : Expr(NodeKind::SizeofExpr, span), is_alignof(is_alignof), operand(operand) {}
  bool is_alignof = false;
  Expr* operand = nullptr;
};

// `typeof(T)`.
struct TypeofTypeExpr final : Expr {
  TypeofTypeExpr(Span span, TypeExpr* type)
      : Expr(NodeKind::TypeofType, span), type(type) {}
  TypeExpr* type = nullptr;
};

// `typeof(expr)`; the operand's static type is used and the operand is not evaluated.
struct TypeofExpr final : Expr {
  TypeofExpr(Span span, Expr* operand)
      : Expr(NodeKind::TypeofExpr, span), operand(operand) {}
  Expr* operand = nullptr;
};

struct OffsetofExpr final : Expr {
  OffsetofExpr(Span span, TypeExpr* type, InternedString field)
      : Expr(NodeKind::Offsetof, span), type(type), field(field) {}
  TypeExpr* type = nullptr;
  InternedString field;
};

// ---------------------------------------------------------------------------- statements

struct Stmt : Node {
 protected:
  Stmt(NodeKind kind, Span span) : Node(kind, span) {}
};

struct BlockStmt final : Stmt {
  explicit BlockStmt(Span span) : Stmt(NodeKind::Block, span) {}
  std::vector<Stmt*> stmts;
};

struct ReturnStmt final : Stmt {
  ReturnStmt(Span span, Expr* value) : Stmt(NodeKind::Return, span), value(value) {}
  Expr* value = nullptr;
};

struct ExprStmt final : Stmt {
  ExprStmt(Span span, Expr* expr) : Stmt(NodeKind::ExprStmt, span), expr(expr) {}
  Expr* expr = nullptr;
};

struct DeclStmt final : Stmt {
  DeclStmt(Span span, TypeExpr* type, bool is_const, bool is_auto, InternedString name,
           Expr* init, bool is_ref = false)
      : Stmt(NodeKind::DeclStmt, span),
        type(type),
        is_const(is_const),
        is_auto(is_auto),
        name(name),
        init(init),
        is_ref(is_ref) {}
  TypeExpr* type = nullptr;  // nullptr when `is_auto`
  bool is_const = false;
  bool is_auto = false;
  InternedString name;
  Expr* init = nullptr;
  bool is_ref = false;  // `ref T` / `const ref T` local binding
  std::vector<std::pair<InternedString, Expr*>> extra_declarators;
};

struct EmptyStmt final : Stmt {
  explicit EmptyStmt(Span span) : Stmt(NodeKind::EmptyStmt, span) {}
};

struct IfStmt final : Stmt {
  IfStmt(Span span, Expr* condition, BlockStmt* then_branch, Stmt* else_branch)
      : Stmt(NodeKind::IfStmt, span),
        condition(condition),
        then_branch(then_branch),
        else_branch(else_branch) {}
  Expr* condition = nullptr;
  BlockStmt* then_branch = nullptr;
  Stmt* else_branch = nullptr;  // nullptr, another IfStmt (`else if`), or a BlockStmt
};

struct WhileStmt final : Stmt {
  WhileStmt(Span span, Expr* condition, BlockStmt* body)
      : Stmt(NodeKind::WhileStmt, span), condition(condition), body(body) {}
  Expr* condition = nullptr;
  BlockStmt* body = nullptr;
};

struct ForStmt final : Stmt {
  ForStmt(Span span, Stmt* init, Expr* condition, Stmt* step, BlockStmt* body)
      : Stmt(NodeKind::ForStmt, span),
        init(init),
        condition(condition),
        step(step),
        body(body) {}
  Stmt* init = nullptr;       // DeclStmt / AssignStmt / ExprStmt, or nullptr
  Expr* condition = nullptr;  // nullptr for `for (;;)`
  Stmt* step = nullptr;       // AssignStmt / ExprStmt, or nullptr
  BlockStmt* body = nullptr;
};

struct MatchArmAst {
  Span span;
  Expr* pattern = nullptr;  // nullptr for '_'
  Expr* guard = nullptr;
  BlockStmt* body = nullptr;  // block arm
  Stmt* single = nullptr;     // single-statement arm (may be ExprStmt for value arms)
  bool is_else = false;       // wildcard written as `else` rather than `_`
};

// `match expr { ... }` in expression position; each arm yields a value.
struct MatchExpr final : Expr {
  MatchExpr(Span span, Expr* scrutinee, std::vector<MatchArmAst> arms)
      : Expr(NodeKind::MatchExpr, span), scrutinee(scrutinee), arms(std::move(arms)) {}
  Expr* scrutinee = nullptr;
  std::vector<MatchArmAst> arms;
};

struct MatchStmt final : Stmt {
  MatchStmt(Span span, Expr* scrutinee, std::vector<MatchArmAst> arms)
      : Stmt(NodeKind::MatchStmt, span), scrutinee(scrutinee), arms(std::move(arms)) {}
  Expr* scrutinee = nullptr;
  std::vector<MatchArmAst> arms;
};

struct LockStmt final : Stmt {
  LockStmt(Span span, BlockStmt* body)
      : Stmt(NodeKind::LockStmt, span), body(body) {}
  BlockStmt* body = nullptr;
};

struct UnsafeStmt final : Stmt {
  UnsafeStmt(Span span, BlockStmt* body, bool has_safety_comment,
             bool safety_comment_empty = false)
      : Stmt(NodeKind::UnsafeStmt, span),
        body(body),
        has_safety_comment(has_safety_comment),
        safety_comment_empty(safety_comment_empty) {}
  BlockStmt* body = nullptr;
  bool has_safety_comment = false;
  bool safety_comment_empty = false;
};

// Value form of `unsafe { ... }` in a whitelisted position (05 S05.6.R02.6).
struct UnsafeValueExpr final : Expr {
  UnsafeValueExpr(Span span, BlockStmt* body, bool has_safety_comment,
                  bool safety_comment_empty = false)
      : Expr(NodeKind::UnsafeValueExpr, span),
        body(body),
        has_safety_comment(has_safety_comment),
        safety_comment_empty(safety_comment_empty) {}
  BlockStmt* body = nullptr;
  bool has_safety_comment = false;
  bool safety_comment_empty = false;
};

struct ForInStmt final : Stmt {
  ForInStmt(Span span, InternedString index_name, InternedString value_name, Expr* iterable,
            Expr* step, BlockStmt* body, bool by_reference = false,
            bool is_const_ref = false)
      : Stmt(NodeKind::ForInStmt, span),
        index_name(index_name),
        value_name(value_name),
        iterable(iterable),
        step(step),
        body(body),
        by_reference(by_reference),
        is_const_ref(is_const_ref) {}
  InternedString index_name;  // invalid when only the value binding is written
  InternedString value_name;
  Expr* iterable = nullptr;
  Expr* step = nullptr;
  BlockStmt* body = nullptr;
  bool by_move = false;       // `for move x in ...`
  bool by_reference = false;  // `for ref x in ...`
  bool is_const_ref = false;  // `for const ref x in ...`
  bool is_para = false;       // `para for x in ...`
  Expr* para_value = nullptr; // expression-form value (`para for ... { ... expr }`)
  Expr* range_end = nullptr;  // `a..b` / `a..=b`; null for sequence iteration
  bool range_inclusive = false;
};

struct ParaStmt final : Stmt {
  ParaStmt(Span span, std::vector<BlockStmt*> sections)
      : Stmt(NodeKind::ParaStmt, span), sections(std::move(sections)) {}
  std::vector<BlockStmt*> sections;
};

struct ParaSectionAst {
  Span span;
  BlockStmt* body = nullptr;  // statements before the final value statement
  Expr* value = nullptr;      // final value expression (null when missing)
};

struct ParaExpr final : Expr {
  ParaExpr(Span span, std::vector<ParaSectionAst> sections)
      : Expr(NodeKind::ParaExpr, span), sections(std::move(sections)) {}
  std::vector<ParaSectionAst> sections;
};

struct ParaForExpr final : Expr {
  ParaForExpr(Span span, ForInStmt* loop)
      : Expr(NodeKind::ParaForExpr, span), loop(loop) {}
  ForInStmt* loop = nullptr;
};

struct BreakStmt final : Stmt {
  explicit BreakStmt(Span span) : Stmt(NodeKind::BreakStmt, span) {}
};

struct ContinueStmt final : Stmt {
  explicit ContinueStmt(Span span) : Stmt(NodeKind::ContinueStmt, span) {}
};

struct ThrowStmt final : Stmt {
  ThrowStmt(Span span, Expr* value, bool rethrow)
      : Stmt(NodeKind::ThrowStmt, span), value(value), rethrow(rethrow) {}
  Expr* value = nullptr;  // nullptr for `throw;`
  bool rethrow = false;
};

struct CatchClause {
  Span span;
  TypeExpr* type = nullptr;
  InternedString name;
  BlockStmt* body = nullptr;
};

struct TryStmt final : Stmt {
  TryStmt(Span span, BlockStmt* body, std::vector<CatchClause> catches)
      : Stmt(NodeKind::TryStmt, span), body(body), catches(std::move(catches)) {}
  BlockStmt* body = nullptr;
  std::vector<CatchClause> catches;
};

struct AssignStmt final : Stmt {
  AssignStmt(Span span, Expr* target, AssignOp op, Expr* value)
      : Stmt(NodeKind::AssignStmt, span), target(target), op(op), value(value) {}
  Expr* target = nullptr;  // only a local identifier for now
  AssignOp op = AssignOp::Assign;
  Expr* value = nullptr;
};

// ---------------------------------------------------------------------------- declarations

struct Param {
  Span span;
  TypeExpr* type = nullptr;
  InternedString name;
  ParamMode mode = ParamMode::Value;
  Expr* default_value = nullptr;
};

enum class CaptureMode : std::uint8_t { Value, Ref, Weak };

struct LambdaCapture {
  InternedString name;
  CaptureMode mode = CaptureMode::Value;
  bool is_this = false;
};

struct LambdaExpr final : Expr {
  LambdaExpr(Span span, std::vector<Param> params, Expr* body, BlockStmt* body_block)
      : Expr(NodeKind::LambdaExpr, span),
        params(std::move(params)),
        body(body),
        body_block(body_block) {}
  std::vector<Param> params;
  std::vector<LambdaCapture> captures;
  bool is_noexcept = false;
  Expr* body = nullptr;
  BlockStmt* body_block = nullptr;
};

// `packed` / `align(N)` on a struct/union declaration (S02.6).
struct LayoutSpec {
  bool packed = false;
  std::uint32_t align = 0;  // 0 = unspecified or not eagerly evaluable
  // The source expression; HIR evaluates it with generic value/type bindings when `align`
  // could not be folded in the parser (value parameters, sizeof/alignof, ...).
  Expr* align_expr = nullptr;
};

struct FieldDecl {
  Span span;
  TypeExpr* type = nullptr;
  InternedString name;
  bool is_private = false;
  bool is_const = false;
  Expr* default_init = nullptr;  // `T x = expr;`
  // `union { ... };` inside a struct or union (03 S03.4.R05): the members are promoted to
  // the enclosing aggregate and share one storage. `name` and `type` are unused here.
  bool is_anonymous_union = false;
  // `unsafe union { ... };`: an unsafe union may hold managed/RC members; the enclosing
  // type owns their lifecycle manually.
  bool is_unsafe_union = false;
  // Layout modifiers on the anonymous union declaration (`packed union { ... };`,
  // `align(N) union { ... };`); unused for ordinary fields.
  LayoutSpec layout;
  std::vector<FieldDecl> anonymous_members;
};

// One entry of a constructor initializer list: `: x(expr), y(expr)`.
struct MemberInit {
  Span span;
  InternedString name;
  Expr* value = nullptr;
  // Delegating constructor arguments (`C(...) : C(a, b, ...)`).
  std::vector<Expr*> args;
};

// One entry of a `promote f{...}` selection (03 S03.2.R03).
enum class PromoteItemKind : std::uint8_t {
  Name,        // absolute: `name`
  Add,         // incremental: `+name`
  Remove,      // incremental: `-name`
  ThisClaim,   // `this.name` / `=this.name`
  FieldClaim,  // `field.name` / `=field.name`
};

struct PromoteItem {
  Span span;
  PromoteItemKind kind = PromoteItemKind::Name;
  InternedString name;
  InternedString field;     // FieldClaim only
  bool from_equal = false;  // `=` form; only valid in incremental mode
};

// `[unsafe] promote [all] [*] field [{...}];` inside a struct/class body.
struct PromoteDecl {
  Span span;
  Span unsafe_span;
  bool is_unsafe = false;
  bool is_all = false;
  // `*field`: the target field is a pointer and the pointee's members are promoted.
  bool is_pointer_target = false;
  bool has_selection = false;
  bool is_incremental = false;
  InternedString field;
  std::vector<PromoteItem> items;
};

struct FuncDecl;  // defined below; struct methods reference it


struct StructDecl final : Node {
  StructDecl(Span span, Visibility visibility, InternedString name,
             std::vector<FieldDecl> fields, std::vector<FuncDecl*> methods,
             std::vector<PromoteDecl> promotes, LayoutSpec layout, bool is_class = false,
             std::vector<TypeExpr*> interfaces = {},
             std::vector<InternedString> type_params = {})
      : Node(NodeKind::StructDecl, span),
        visibility(visibility),
        name(name),
        fields(std::move(fields)),
        methods(std::move(methods)),
        promotes(std::move(promotes)),
        layout(layout),
        is_class(is_class),
        interfaces(std::move(interfaces)),
        type_params(std::move(type_params)) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  std::vector<FieldDecl> fields;
  std::vector<FuncDecl*> methods;
  std::vector<PromoteDecl> promotes;
  LayoutSpec layout;
  bool is_class = false;
  bool is_shared = false;
  bool is_const_decl = false;  // `const class` / `const struct` (decision 109)
  bool is_nocopy = false;
  bool is_nomove = false;
  std::vector<TypeExpr*> interfaces;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  // Parallel to type_params: `true` for `<N: isize>` value parameters (S10.3.R10).
  std::vector<bool> value_params;
};

struct UnionDecl final : Node {
  UnionDecl(Span span, Visibility visibility, InternedString name,
            std::vector<FieldDecl> fields, LayoutSpec layout)
      : Node(NodeKind::UnionDecl, span),
        visibility(visibility),
        name(name),
        fields(std::move(fields)),
        layout(layout) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  std::vector<FieldDecl> fields;
  LayoutSpec layout;
  // `unsafe union U { ... }`: managed/RC members are allowed; the union has no automatic
  // lifecycle (bit-copy/no drop) and member access requires unsafe.
  bool is_unsafe = false;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  // Parallel to type_params: `true` for `<N: isize>` value parameters (S10.3.R10).
  std::vector<bool> value_params;
};

struct EnumVariantDecl {
  Span span;
  InternedString name;
  bool has_value = false;
  std::int64_t value = 0;
  // Explicit initializer expression, evaluated by the HIR manifest evaluator.
  const Expr* value_expr = nullptr;
};

struct EnumDecl final : Node {
  EnumDecl(Span span, Visibility visibility, InternedString name,
           std::vector<EnumVariantDecl> variants, TypeExpr* underlying = nullptr)
      : Node(NodeKind::EnumDecl, span),
        visibility(visibility),
        name(name),
        variants(std::move(variants)),
        underlying(underlying) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  std::vector<EnumVariantDecl> variants;
  // `enum E : T {`: T is the underlying integer scalar; null means the default `int`.
  TypeExpr* underlying = nullptr;
};

struct InterfaceMethodDecl {
  Span span;
  InternedString name;
  TypeExpr* return_type = nullptr;
  std::vector<Param> params;
  bool is_const = false;
  bool is_static = false;
  bool is_virtual = false;
  bool is_override = false;
  bool is_final = false;
  bool is_unsafe = false;
  bool returns_ref = false;
  bool returns_const_ref = false;
  bool is_operator = false;
  InternedString operator_symbol;  // e.g. "+", "[]"
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  std::vector<bool> value_params;
  // `where` constraints on enclosing interface type parameters (not declared here).
  std::vector<std::pair<InternedString, ConstraintExpr*>> outer_constraints;
  bool is_noexcept = false;
  BlockStmt* body = nullptr;  // default method body, if any
};

struct InterfaceDecl final : Node {
  InterfaceDecl(Span span, Visibility visibility, InternedString name,
                std::vector<InterfaceMethodDecl> methods,
                std::vector<TypeExpr*> supers = {},
                std::vector<InternedString> type_params = {})
      : Node(NodeKind::InterfaceDecl, span),
        visibility(visibility),
        name(name),
        methods(std::move(methods)),
        supers(std::move(supers)),
        type_params(std::move(type_params)) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  // `sealed interface` (S09.3.R01.6): implementers and direct sub-interfaces must live in
  // the same library; the family feeds match exhaustiveness.
  bool is_sealed = false;
  std::vector<InterfaceMethodDecl> methods;
  std::vector<TypeExpr*> supers;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  // Parallel to type_params: `true` for `<N: isize>` value parameters (S10.3.R10).
  std::vector<bool> value_params;
};

struct VariantAltDecl {
  Span span;
  InternedString name;
  std::vector<TypeExpr*> payload;
};

struct VariantDecl final : Node {
  VariantDecl(Span span, Visibility visibility, InternedString name,
              std::vector<VariantAltDecl> alternatives)
      : Node(NodeKind::VariantDecl, span),
        visibility(visibility),
        name(name),
        alternatives(std::move(alternatives)) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  std::vector<VariantAltDecl> alternatives;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
};

struct ExportVarDecl final : Node {
  ExportVarDecl(Span span, Visibility visibility, InternedString name, TypeExpr* type)
      : Node(NodeKind::ExportVarDecl, span),
        visibility(visibility),
        name(name),
        type(type) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  TypeExpr* type = nullptr;
  Expr* initializer = nullptr;
};

struct ExternVarDecl final : Node {
  ExternVarDecl(Span span, Visibility visibility, InternedString name, TypeExpr* type)
      : Node(NodeKind::ExternVarDecl, span),
        visibility(visibility),
        name(name),
        type(type) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  TypeExpr* type = nullptr;
};

struct GlobalConstDecl final : Node {
  GlobalConstDecl(Span span, Visibility visibility, InternedString name, TypeExpr* type,
                  Expr* init)
      : Node(NodeKind::GlobalConstDecl, span),
        visibility(visibility),
        name(name),
        type(type),
        init(init) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  TypeExpr* type = nullptr;  // nullptr when `is_auto` (type inferred from initializer)
  Expr* init = nullptr;
  bool is_auto = false;
  // Textual order among unit-level const/unsafe-variable declarations (S15.7.R01.2).
  std::uint32_t declaration_order = 0;
};

struct GlobalVarDecl final : Node {
  GlobalVarDecl(Span span, Visibility visibility, InternedString name, TypeExpr* type,
                bool is_unsafe)
      : Node(NodeKind::GlobalVarDecl, span),
        visibility(visibility),
        name(name),
        type(type),
        is_unsafe(is_unsafe) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  TypeExpr* type = nullptr;
  bool is_unsafe = false;
  // Runtime initializer (`unsafe T x = expr;`); null for a bare zero-initialized variable.
  Expr* init = nullptr;
  std::uint32_t declaration_order = 0;
};

struct ExtendDecl final : Node {
  ExtendDecl(Span span, TypeExpr* target, std::vector<TypeExpr*> interfaces,
             std::vector<FuncDecl*> methods = {},
             Visibility visibility = Visibility::None)
      : Node(NodeKind::ExtendDecl, span),
        target(target),
        interfaces(std::move(interfaces)),
        methods(std::move(methods)),
        visibility(visibility) {}
  TypeExpr* target = nullptr;
  std::vector<TypeExpr*> interfaces;
  // `extend T { ... }` methods; empty for the `extend T with I;` conformance form.
  std::vector<FuncDecl*> methods;
  Visibility visibility = Visibility::None;
};

struct TypeAliasDecl final : Node {
  TypeAliasDecl(Span span, Visibility visibility, InternedString name, TypeExpr* target)
      : Node(NodeKind::TypeAliasDecl, span),
        visibility(visibility),
        name(name),
        target(target) {}
  Visibility visibility = Visibility::None;
  InternedString name;
  TypeExpr* target = nullptr;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  // Parallel to type_params: `true` for `<N: isize>` value parameters (S10.3.R10).
  std::vector<bool> value_params;
};

struct FuncDecl final : Node {
  FuncDecl(Span span, Visibility visibility, bool is_unsafe, bool returns_ref,
           TypeExpr* return_type, InternedString name, std::vector<Param> params,
           BlockStmt* body)
      : Node(NodeKind::FuncDecl, span),
        visibility(visibility),
        is_unsafe(is_unsafe),
        returns_ref(returns_ref),
        return_type(return_type),
        name(name),
        params(std::move(params)),
        body(body) {}
  Visibility visibility = Visibility::None;
  bool is_unsafe = false;
  bool is_constructor = false;
  bool is_implicit = false;
  bool is_destructor = false;
  bool is_copy_constructor = false;
  bool is_move_constructor = false;
  bool is_copy_assignment = false;
  bool is_move_assignment = false;
  bool is_operator = false;
  InternedString operator_symbol;  // e.g. "+", "+=", "[]", "=", "<"
  bool is_extern = false;
  bool is_export = false;
  bool is_builtin = false;
  bool is_noexcept = false;
  bool is_variadic = false;
  bool is_const_method = false;
  bool is_move_method = false;  // consuming receiver: `T unwrap() move`
  bool is_static_method = false;
  bool is_private = false;
  bool returns_ref = false;
  bool returns_const_ref = false;
  TypeExpr* return_type = nullptr;
  InternedString name;
  std::vector<Param> params;
  std::vector<MemberInit> member_inits;
  std::vector<InternedString> type_params;
  std::vector<ConstraintExpr*> type_constraints;
  // Parallel to type_params: `true` for `<N: isize>` value parameters (S10.3.R10).
  std::vector<bool> value_params;
  // `where` constraints on enclosing type parameters (methods only).
  std::vector<std::pair<InternedString, ConstraintExpr*>> outer_constraints;
  BlockStmt* body = nullptr;  // nullptr for a declaration (`;`)
};

// One item of a `use` declaration: the written unit name (relative dots stripped) and an
// optional qualifier alias (`use a.b as x;`). S15.3.R02/R03.
struct UseDecl {
  std::string name;
  std::string alias;
  Span span;
  Span alias_span;
};

// Owns every node. `make` returns a stable pointer; nodes live until the Program dies.
class Program {
 public:
  Program() = default;
  Program(Program&&) = default;
  Program& operator=(Program&&) = default;
  Program(const Program&) = delete;
  Program& operator=(const Program&) = delete;

  template <class T, class... Args>
  T* make(Args&&... args) {
    static_assert(std::is_base_of_v<Node, T>, "AST nodes must derive from ast::Node");
    auto node = std::make_unique<T>(std::forward<Args>(args)...);
    T* raw = node.get();
    nodes_.push_back(std::move(node));
    return raw;
  }

  FileId file;
  std::string unit_name;
  // Unit header gate (S15.3.R01.4); Internal is the default and the no-header case.
  Visibility unit_visibility = Visibility::Internal;
  std::vector<UseDecl> uses;
  // End offset of the last selected `use` statement in the spliced unit (S15.7.R01.2):
  // runtime-initialized unit objects must follow every selected use.
  std::uint32_t last_use_end = 0;
  std::uint32_t next_declaration_order = 1;
  std::vector<StructDecl*> structs;
  std::vector<EnumDecl*> enums;
  std::vector<UnionDecl*> unions;
  std::vector<VariantDecl*> variants;
  std::vector<InterfaceDecl*> interfaces;
  std::vector<ExternVarDecl*> extern_vars;
  std::vector<GlobalConstDecl*> global_consts;
  std::vector<GlobalVarDecl*> global_vars;
  std::vector<ExtendDecl*> extends;
  std::vector<TypeAliasDecl*> type_aliases;
  std::vector<ExportVarDecl*> export_vars;
  std::vector<FuncDecl*> functions;
  // Fragments such as f-string interpolations are parsed by a nested Parser; their arena must
  // outlive the outer Program.
  std::vector<std::shared_ptr<Program>> embedded_programs;

 private:
  std::vector<std::unique_ptr<Node>> nodes_;
};

}  // namespace muc::ast
