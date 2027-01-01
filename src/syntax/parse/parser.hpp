// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

// owns:      recursive-descent parsing of the 0.1 subset the walking skeleton needs
// not:       name/type resolution, `#if` splicing, or the full grammar
// pass:      syntax
// concept:   parsing

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "config/compiler_limits.hpp"
#include "diag/diagnostic_sink.hpp"
#include "source/source_manager.hpp"
#include "syntax/ast/ast.hpp"
#include "syntax/lex/token.hpp"

namespace muc {

class StringInterner;

class Parser {
 public:
  Parser(const TokenStream& tokens, const SourceManager& sources, StringInterner& interner,
         DiagnosticSink& diag, std::uint32_t max_nesting = kDefaultMaxNesting,
         const std::vector<std::string>& imported_types = {});

  // Always returns a Program; failures are reported to the sink and the offending construct is
  // skipped so parsing can continue.
  ast::Program parse_program();

 private:
  // Recursive-descent nesting guard; the limit is configurable (default 256, matching the
  // semantic recursion limit). Exceeding it is a clean diagnostic, never a stack crash.
  std::uint32_t max_nesting_ = kDefaultMaxNesting;
  std::size_t nesting_depth_ = 0;
  bool nesting_reported_ = false;
  [[nodiscard]] bool enter_nesting();
  void leave_nesting();
  struct NestingGuard {
    explicit NestingGuard(Parser& parser)
        : parser_(parser), ok_(parser.enter_nesting()) {}
    ~NestingGuard() { parser_.leave_nesting(); }
    [[nodiscard]] bool ok() const { return ok_; }
    Parser& parser_;
    bool ok_;
  };

  // token cursor
  bool unit_header_allowed_ = false;
  bool extend_target_params_ = false;
  bool unit_header_seen_ = false;
  [[nodiscard]] const Token& peek(std::size_t ahead = 0) const;
  [[nodiscard]] bool at(TokenKind kind) const;
  [[nodiscard]] bool at_end() const;
  const Token& advance();
  bool match(TokenKind kind);
  bool expect(TokenKind kind, std::string_view what);
  [[nodiscard]] const Token& previous_token() const;
  [[nodiscard]] Span finish(Span start) const;
  [[nodiscard]] std::string_view token_text(const Token& token) const;
  [[nodiscard]] InternedString intern(const Token& token);

  void error(const Token& token, DiagId id, std::string message);
  void error(Span span, DiagId id, std::string message);
  void error_expected(std::string_view what);
  // Reject a syntactic element whose tokens come from different `#if` arms (18 S18.4.R02).
  void check_directive_split(std::size_t begin, std::size_t end, const char* what);
  void check_directive_statement(std::size_t begin, std::size_t end, const char* what);
  void check_directive_boundary(const Token& left, const Token& right, const char* what);
  void check_match_conditional_arms(std::size_t open_index, std::size_t close_index);
  struct DirectiveSplitGuard {
    Parser& parser;
    std::size_t begin;
    const char* what;
    std::size_t extra_after;
    DirectiveSplitGuard(Parser& parser, std::size_t begin, const char* what,
                        std::size_t extra_after = 0);
    ~DirectiveSplitGuard();
  };
  struct DirectiveStatementGuard {
    Parser& parser;
    std::size_t begin;
    const char* what;
    DirectiveStatementGuard(Parser& parser, std::size_t begin, const char* what);
    ~DirectiveStatementGuard();
  };

  // declarations
  void parse_top_item();
  // Parses zero or more `packed` / `align(N)` modifiers. Returns false after reporting a
  // malformed `align(...)`; the caller performs its own statement/item recovery.
  bool parse_layout_modifiers(ast::LayoutSpec& layout);
  void parse_function(ast::Visibility visibility, bool is_unsafe,
                      bool is_extern = false, bool is_export = false,
                      bool is_builtin = false);
  ast::StructDecl* parse_struct_decl(ast::Visibility visibility, ast::LayoutSpec layout,
                                     bool is_class = false);
  // Parses one `promote` member declaration after the keyword was recognized. `start` is the
  // first token (including `unsafe`); returns false after a diagnostic and leaves recovery to
  // the caller.
  bool parse_promote_decl(std::vector<ast::PromoteDecl>& promotes, bool is_private,
                          bool is_unsafe, Span start);
  ast::EnumDecl* parse_enum_decl(ast::Visibility visibility);
  ast::UnionDecl* parse_union_decl(ast::Visibility visibility, ast::LayoutSpec layout,
                                 bool is_unsafe = false);
  // Parses a union member list after its `{`, through the closing `}`. Shared by named union
  // declarations and anonymous unions; `is_private` is the enclosing section's visibility.
  bool parse_union_member_list(std::vector<ast::FieldDecl>& fields, bool is_private);
  ast::VariantDecl* parse_variant_decl(ast::Visibility visibility, ast::LayoutSpec layout);
  ast::InterfaceDecl* parse_interface_decl(ast::Visibility visibility,
                                           bool is_sealed = false);
  ast::TypeAliasDecl* parse_type_alias(ast::Visibility visibility);
  [[nodiscard]] bool type_alias_ahead() const;
  std::vector<ast::FuncDecl*> parse_extend_methods(
      const std::vector<InternedString>& target_type_params);
  [[nodiscard]] bool at_function_start() const;
  [[nodiscard]] bool at_greater() const;
  [[nodiscard]] bool generic_call_ahead() const;
  [[nodiscard]] bool generic_type_access_ahead(std::size_t ahead = 0) const;
  bool consume_greater();
  void skip_top_item();
  void skip_statement();
  // Rewinds to `arm_begin` and skips one malformed match arm (header ':' + body, or a
  // top-level ';'); stops before the match's closing '}'.
  void recover_match_arm(std::size_t arm_begin);

  // types
  ast::TypeExpr* parse_type();
  ast::TypeExpr* parse_type_core();
  [[nodiscard]] bool at_primitive_type() const;

  // statements
  ast::BlockStmt* parse_block(bool value_block = false);
  ast::Stmt* parse_statement();
  ast::Stmt* parse_return_statement();
  ast::Stmt* parse_decl_statement(bool consume_semicolon = true);
  ast::Stmt* parse_expr_statement(bool consume_semicolon = true);
  ast::Stmt* make_increment(ast::Expr* target, Span span, bool increment);
  ast::Stmt* parse_if_statement();
  ast::Expr* parse_if_expression();
  ast::Stmt* parse_while_statement();
  ast::Stmt* parse_for_statement();
  ast::Stmt* parse_for_in_statement(bool is_para = false,
                                    ast::Expr** para_value = nullptr);
  ast::BlockStmt* parse_para_for_body(ast::Expr** para_value);
  ast::Stmt* parse_unsafe_statement();
  ast::Stmt* parse_lock_statement();
  ast::Stmt* parse_try_statement();
  ast::Stmt* parse_throw_statement();
  ast::Stmt* parse_para_statement();
  ast::Expr* parse_para_expression();
  ast::Expr* parse_value_expression();
  ast::Expr* parse_unsafe_value_expression();
  [[nodiscard]] bool expect_statement_semicolon();
  [[nodiscard]] bool parse_match_arm_body(ast::MatchArmAst& arm, bool expression_context);
  [[nodiscard]] bool lambda_ahead() const;
  ast::Expr* parse_lambda_expression();
  ast::Stmt* parse_match_statement();
  ast::Expr* parse_match_expression();
  enum class SafetyComment { None, Empty, Present };
  [[nodiscard]] SafetyComment safety_comment_before(const Token& token) const;
  [[nodiscard]] bool has_safety_doc_before(const Token& token) const;
  void check_unsafe_fn_safety_doc(const Token& unsafe_token);
  [[nodiscard]] bool at_decl_statement() const;
  [[nodiscard]] bool para_postfix_expression_ahead() const;
  [[nodiscard]] bool keyword_construct_ends_block() const;
  [[nodiscard]] bool if_expression_ends_block() const;
  [[nodiscard]] bool generic_decl_ahead(std::size_t less_pos) const;
  std::vector<ast::Param> parse_params(bool* variadic = nullptr);
  ast::ConstraintExpr* parse_constraint();
  ast::ConstraintExpr* parse_constraint_term();
  [[nodiscard]] bool at_where_clause() const;
  // Parses a `where T: constraint, U: constraint` clause; own type parameters fill the
  // parallel `type_constraints` slots, enclosing type parameters go to `outer_constraints`.
  void parse_where_clause(const std::vector<InternedString>& type_params,
                          std::vector<ast::ConstraintExpr*>& type_constraints,
                          std::vector<std::pair<InternedString, ast::ConstraintExpr*>>*
                              outer_constraints);
  ast::Expr* parse_fragment(Span range);
  ast::FString* parse_fstring(const Token& token, std::string_view source);

  // expressions
  ast::Expr* parse_expression();
  ast::Expr* parse_or();
  ast::Expr* parse_and();
  ast::Expr* parse_not();
  ast::Expr* parse_equality();
  ast::Expr* parse_relational();
  void consume_chained_comparison_tail();
  ast::Expr* parse_bit_or();
  ast::Expr* parse_bit_xor();
  ast::Expr* parse_bit_and();
  ast::Expr* parse_shift();
  ast::Expr* parse_additive();
  ast::Expr* parse_multiplicative();
  ast::Expr* parse_unary();
  ast::Expr* parse_postfix();
  [[nodiscard]] bool sizeof_like_type_operand() const;
  ast::Expr* parse_primary();
  ast::Expr* make_unary(Span span, ast::UnaryOp op, ast::Expr* operand);
  ast::Expr* make_binary(Span span, ast::BinaryOp op, ast::Expr* lhs, ast::Expr* rhs);

  const TokenStream& tokens_;
  const SourceManager& sources_;
  StringInterner& interner_;
  DiagnosticSink& diag_;
  std::size_t pos_ = 0;
  int pending_greater_ = 0;
  std::size_t previous_ = 0;
  // True while parsing statements directly inside a `{ ... }` block: the final simple
  // statement before `}` may omit its semicolon (05 S05.1.R04).
  bool allow_trailing_semicolon_elision_ = false;
  // True while parsing the body of an expression-position value block; a final statement
  // that starts with `match`/`para`/`if` is parsed as its expression form.
  bool value_block_context_ = false;
  // Nesting depth of `unsafe` blocks; a value-form unsafe block is only legal at depth 0.
  std::size_t unsafe_block_depth_ = 0;
  ast::Program program_;
  // User type names declared so far; used to tell `P* q` (declaration) from `a * b`.
  std::unordered_set<std::string> declared_types_;
  // Type parameters of the generic declaration currently being parsed, so `T[] x` / `T* p`
  // are declarations. Nested declarations save and restore the set.
  std::unordered_set<std::string> scoped_type_params_;
  std::vector<std::unordered_set<std::string>> saved_type_params_;
  // Inside a generic value-argument expression `>` closes the argument list, not a comparison.
  bool parsing_generic_value_arg_ = false;
  class ScopedTypeParams {
   public:
    ScopedTypeParams(Parser& parser,
                     const std::vector<InternedString>& parameters,
                     const StringInterner& interner);
    ~ScopedTypeParams();
    ScopedTypeParams(const ScopedTypeParams&) = delete;
    ScopedTypeParams& operator=(const ScopedTypeParams&) = delete;

   private:
    Parser& parser_;
  };
  // Integer values of top-level `const` declarations, for `align(N)` (text order).
  std::unordered_map<std::string, std::int64_t> manifest_values_;
  [[nodiscard]] std::optional<std::int64_t> eval_int_constant(const ast::Expr& expr) const;
};

}  // namespace muc
