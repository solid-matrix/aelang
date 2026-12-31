#ifndef AE_SYNTAX_SYNTAX_H
#define AE_SYNTAX_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>

#define SYNTAX_KIND_ID_MASK       0x00FFFFFFu
#define SYNTAX_KIND_CATEGORY_MASK 0x3F000000u

typedef enum SyntaxKind {
    SYNTAX_CATEGORY_PROGRAM = 1u << 24,
    SYNTAX_CATEGORY_DECL    = 1u << 25,
    SYNTAX_CATEGORY_EXPR    = 1u << 26,
    SYNTAX_CATEGORY_STMT    = 1u << 27,
    SYNTAX_CATEGORY_TYPE    = 1u << 28,
    SYNTAX_CATEGORY_AUX     = 1u << 29,

    // PROGRAM
    SYNTAX_KIND_PROGRAM                = SYNTAX_CATEGORY_PROGRAM | 1u,

    // DECL
    SYNTAX_KIND_STRUCT_DECL            = SYNTAX_CATEGORY_DECL | 2u,
    SYNTAX_KIND_UNION_DECL             = SYNTAX_CATEGORY_DECL | 3u,
    SYNTAX_KIND_VARIANT_DECL           = SYNTAX_CATEGORY_DECL | 4u,
    SYNTAX_KIND_ENUM_DECL              = SYNTAX_CATEGORY_DECL | 5u,
    SYNTAX_KIND_LET_DECL               = SYNTAX_CATEGORY_DECL | 6u,
    SYNTAX_KIND_FUNC_DECL              = SYNTAX_CATEGORY_DECL | 7u,

    // STMT
    SYNTAX_KIND_BLOCK_STMT             = SYNTAX_CATEGORY_STMT | 8u,
    SYNTAX_KIND_LET_STMT               = SYNTAX_CATEGORY_STMT | 9u,
    SYNTAX_KIND_SET_STMT               = SYNTAX_CATEGORY_STMT | 10u,
    SYNTAX_KIND_IF_STMT                = SYNTAX_CATEGORY_STMT | 11u,
    SYNTAX_KIND_WHILE_STMT             = SYNTAX_CATEGORY_STMT | 12u,
    SYNTAX_KIND_DEFER_STMT             = SYNTAX_CATEGORY_STMT | 13u,
    SYNTAX_KIND_BREAK_STMT             = SYNTAX_CATEGORY_STMT | 14u,
    SYNTAX_KIND_CONTINUE_STMT          = SYNTAX_CATEGORY_STMT | 15u,
    SYNTAX_KIND_RETURN_STMT            = SYNTAX_CATEGORY_STMT | 16u,
    SYNTAX_KIND_EXPR_STMT              = SYNTAX_CATEGORY_STMT | 17u,

    // EXPR
    SYNTAX_KIND_UNARY_EXPR             = SYNTAX_CATEGORY_EXPR | 18u,
    SYNTAX_KIND_BINARY_EXPR            = SYNTAX_CATEGORY_EXPR | 19u,
    SYNTAX_KIND_IS_EXPR                = SYNTAX_CATEGORY_EXPR | 20u,
    SYNTAX_KIND_AS_EXPR                = SYNTAX_CATEGORY_EXPR | 21u,
    SYNTAX_KIND_DOT_EXPR               = SYNTAX_CATEGORY_EXPR | 22u,
    SYNTAX_KIND_CALL_EXPR              = SYNTAX_CATEGORY_EXPR | 23u,
    SYNTAX_KIND_INDEX_EXPR             = SYNTAX_CATEGORY_EXPR | 24u,
    SYNTAX_KIND_PARENTHESIZED_EXPR     = SYNTAX_CATEGORY_EXPR | 25u,
    SYNTAX_KIND_BUILTIN_EXPR           = SYNTAX_CATEGORY_EXPR | 26u,
    SYNTAX_KIND_INTEGER_LITERAL_EXPR   = SYNTAX_CATEGORY_EXPR | 27u,
    SYNTAX_KIND_FLOAT_LITERAL_EXPR     = SYNTAX_CATEGORY_EXPR | 28u,
    SYNTAX_KIND_RUNE_LITERAL_EXPR      = SYNTAX_CATEGORY_EXPR | 29u,
    SYNTAX_KIND_STRING_LITERAL_EXPR    = SYNTAX_CATEGORY_EXPR | 30u,
    SYNTAX_KIND_COMPOSITE_LITERAL_EXPR = SYNTAX_CATEGORY_EXPR | 31u,

    // TYPE
    SYNTAX_KIND_REFERENCE_TYPE         = SYNTAX_CATEGORY_TYPE | 32u,
    SYNTAX_KIND_ARRAY_TYPE             = SYNTAX_CATEGORY_TYPE | 33u,
    SYNTAX_KIND_FUNC_TYPE              = SYNTAX_CATEGORY_TYPE | 34u,

    // AUX
    SYNTAX_KIND_IDENTIFIER             = SYNTAX_CATEGORY_AUX | 35u,
    SYNTAX_KIND_NAME_SEGMENT           = SYNTAX_CATEGORY_AUX | 36u,
    SYNTAX_KIND_ANNOTATION             = SYNTAX_CATEGORY_AUX | 37u,
    SYNTAX_KIND_GENERIC_PARAMETER      = SYNTAX_CATEGORY_AUX | 38u,
    SYNTAX_KIND_ASSOCIATED             = SYNTAX_CATEGORY_AUX | 39u,
    SYNTAX_KIND_CALL_PARAMETER         = SYNTAX_CATEGORY_AUX | 40u,
    SYNTAX_KIND_STATIC_REQUIRE         = SYNTAX_CATEGORY_AUX | 41u,
    SYNTAX_KIND_CAPABILITY_REQUIRE     = SYNTAX_CATEGORY_AUX | 42u,
    SYNTAX_KIND_FIELD                  = SYNTAX_CATEGORY_AUX | 43u,
    SYNTAX_KIND_VARIANT_CASE           = SYNTAX_CATEGORY_AUX | 44u,
    SYNTAX_KIND_ENUM_MEMBER            = SYNTAX_CATEGORY_AUX | 45u,
    SYNTAX_KIND_NAMED_ELEMENT          = SYNTAX_CATEGORY_AUX | 46u,

    // EXPR and TYPE
    SYNTAX_KIND_NAMED                  = SYNTAX_CATEGORY_EXPR | SYNTAX_CATEGORY_TYPE | 47u,

    // Additional EXPR
    SYNTAX_KIND_BYTE_LITERAL_EXPR      = SYNTAX_CATEGORY_EXPR | 48u,

    // Additional STMT and AUX
    SYNTAX_KIND_MATCH_STMT             = SYNTAX_CATEGORY_STMT | 49u,
    SYNTAX_KIND_MATCH_ARM              = SYNTAX_CATEGORY_AUX  | 50u,
    SYNTAX_KIND_MATCH_CASE             = SYNTAX_CATEGORY_AUX  | 51u,
    SYNTAX_KIND_METHOD_CALL_EXPR       = SYNTAX_CATEGORY_EXPR | 52u,
} SyntaxKind;

static inline bool ae_syntax_kind_is_decl(SyntaxKind kind) {
    return (kind & SYNTAX_CATEGORY_DECL) != 0u;
}

static inline bool ae_syntax_kind_is_stmt(SyntaxKind kind) {
    return (kind & SYNTAX_CATEGORY_STMT) != 0u;
}

static inline bool ae_syntax_kind_is_expr(SyntaxKind kind) {
    return (kind & SYNTAX_CATEGORY_EXPR) != 0u;
}

static inline bool ae_syntax_kind_is_type(SyntaxKind kind) {
    return (kind & SYNTAX_CATEGORY_TYPE) != 0u;
}

static inline bool ae_syntax_kind_is_aux(SyntaxKind kind) {
    return (kind & SYNTAX_CATEGORY_AUX) != 0u;
}

typedef enum SyntaxOperator {
    // Unary
    SYNTAX_OPERATOR_NEGATIVE = 0,       // -
    SYNTAX_OPERATOR_LOGICAL_NOT = 1,    // !
    SYNTAX_OPERATOR_BITWISE_NOT = 2,    // ~
    SYNTAX_OPERATOR_DEREFERENCE = 3,    // *

    // Arithmetic
    SYNTAX_OPERATOR_ADD = 4,            // +
    SYNTAX_OPERATOR_SUBTRACT = 5,       // -
    SYNTAX_OPERATOR_MULTIPLY = 6,       // *
    SYNTAX_OPERATOR_DIVIDE = 7,         // /
    SYNTAX_OPERATOR_REMAINDER = 8,      // %

    // Bitwise
    SYNTAX_OPERATOR_BITWISE_AND = 9,    // &
    SYNTAX_OPERATOR_BITWISE_OR = 10,    // |
    SYNTAX_OPERATOR_BITWISE_XOR = 11,   // ^
    SYNTAX_OPERATOR_SHIFT_LEFT = 12,    // <<
    SYNTAX_OPERATOR_SHIFT_RIGHT = 13,   // >>

    // Comparison
    SYNTAX_OPERATOR_EQUAL = 14,         // ==
    SYNTAX_OPERATOR_NOT_EQUAL = 15,     // !=
    SYNTAX_OPERATOR_LESS = 16,          // <
    SYNTAX_OPERATOR_GREATER = 17,       // >
    SYNTAX_OPERATOR_LESS_EQUAL = 18,    // <=
    SYNTAX_OPERATOR_GREATER_EQUAL = 19, // >=

    // Logical
    SYNTAX_OPERATOR_LOGICAL_AND = 20,   // &&
    SYNTAX_OPERATOR_LOGICAL_OR = 21,    // ||
} SyntaxOperator;

typedef enum SyntaxReferenceModifier {
    SYNTAX_REFERENCE_MODIFIER_READWRITE = 0,
    SYNTAX_REFERENCE_MODIFIER_READONLY = 1,
    SYNTAX_REFERENCE_MODIFIER_WRITEONLY = 2,
    SYNTAX_REFERENCE_MODIFIER_NOACCESS = 3,
} SyntaxReferenceModifier;

typedef struct SyntaxNode {
    SyntaxKind kind;
    Span span;
} SyntaxNode;

AE_SLICE_DECLARE(SyntaxNodeSlice, ae_syntax_node_slice, const SyntaxNode *);

typedef struct SyntaxComment {
    Span span;         /* Raw comment byte span [begin, end) incl. '//' or '///', excl. CR/LF */
    uint32_t line;     /* 1-based line number */
    bool is_doc;       /* true iff comment begins with "///" */
    bool is_inline;    /* true iff at least one code token appeared earlier on the same line */
    bool blank_before; /* true iff at least one blank line precedes this comment */
} SyntaxComment;

AE_SLICE_DECLARE(SyntaxCommentSlice, ae_syntax_comment_slice, SyntaxComment);

typedef struct SyntaxProgram {
    SyntaxNode header;
    SyntaxNodeSlice declarations;
    SyntaxCommentSlice comments; /* Populated iff collect_comments == true; otherwise empty */
} SyntaxProgram;

typedef struct SyntaxIdentifier {
    SyntaxNode header;
    StringView value;
} SyntaxIdentifier;

typedef struct SyntaxNameSegment {
    SyntaxNode header;
    const SyntaxIdentifier *identifier;
    SyntaxNodeSlice generic_arguments;
} SyntaxNameSegment;

typedef struct SyntaxNamed {
    SyntaxNode header;
    SyntaxNodeSlice segments;
} SyntaxNamed;

typedef struct SyntaxGenericParameter {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *type;
} SyntaxGenericParameter;

typedef struct SyntaxAnnotation {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice arguments;
    bool has_argument_list;
} SyntaxAnnotation;

typedef struct SyntaxCallParameter {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *type;
} SyntaxCallParameter;

typedef enum SyntaxReturnKind {
    SYNTAX_RETURN_NONE = 0,
    SYNTAX_RETURN_TYPE = 1,
    SYNTAX_RETURN_NEVER = 2,
} SyntaxReturnKind;

typedef struct SyntaxStaticRequire {
    SyntaxNode header;
    const SyntaxNode *condition;
} SyntaxStaticRequire;

typedef struct SyntaxCapabilityRequire {
    SyntaxNode header;
    const SyntaxIdentifier *type_name;
    const SyntaxIdentifier *function_name;
    SyntaxNodeSlice parameter_types;
    const SyntaxIdentifier *calling_convention;
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type;
} SyntaxCapabilityRequire;

typedef struct SyntaxAssociated {
    SyntaxNode header;
    const SyntaxIdentifier *type_name;
    SyntaxNodeSlice generic_names;
} SyntaxAssociated;

typedef struct SyntaxStructDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters;
    SyntaxNodeSlice require_clauses;
    SyntaxNodeSlice fields;
    bool has_body;
} SyntaxStructDecl;

typedef struct SyntaxUnionDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters;
    SyntaxNodeSlice require_clauses;
    SyntaxNodeSlice fields;
    bool has_body;
} SyntaxUnionDecl;

typedef struct SyntaxVariantDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters;
    const SyntaxNode *tag_type;
    SyntaxNodeSlice require_clauses;
    SyntaxNodeSlice cases;
    bool has_body;
} SyntaxVariantDecl;

typedef struct SyntaxEnumDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *underlying_type;
    SyntaxNodeSlice members;
    bool has_body;
} SyntaxEnumDecl;

typedef struct SyntaxField {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *type;
} SyntaxField;

typedef struct SyntaxVariantCase {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *payload_type;
} SyntaxVariantCase;

typedef struct SyntaxEnumMember {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxIdentifier *name;
    const SyntaxNode *value;
} SyntaxEnumMember;

typedef struct SyntaxLetDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxAssociated *associated;
    const SyntaxIdentifier *name;
    const SyntaxNode *type;
    const SyntaxNode *initializer;
    bool is_var_storage;
    Span var_span;
} SyntaxLetDecl;

struct SyntaxBlockStmt;

typedef struct SyntaxFuncDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations;
    const SyntaxAssociated *associated;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters;
    SyntaxNodeSlice parameters;
    const SyntaxIdentifier *calling_convention;
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type;
    SyntaxNodeSlice require_clauses;
    const struct SyntaxBlockStmt *body;
} SyntaxFuncDecl;

typedef struct SyntaxBlockStmt {
    SyntaxNode header;
    SyntaxNodeSlice statements;
} SyntaxBlockStmt;

typedef struct SyntaxLetStmt {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    const SyntaxNode *type; /* NULL when omitted */
    const SyntaxNode *initializer;
    bool is_var_storage;
    Span var_span;
} SyntaxLetStmt;

typedef struct SyntaxSetStmt {
    SyntaxNode header;
    const SyntaxNode *lhs;
    const SyntaxNode *rhs;
} SyntaxSetStmt;

typedef struct SyntaxIfStmt {
    SyntaxNode header;
    const SyntaxNode *condition;
    const SyntaxBlockStmt *then_branch;
    const SyntaxNode *else_branch;
} SyntaxIfStmt;

typedef struct SyntaxMatchCase {
    SyntaxNode header;
    const SyntaxIdentifier *case_name;
    const SyntaxIdentifier *binding_name; /* NULL when omitted */
} SyntaxMatchCase;

typedef struct SyntaxMatchArm {
    SyntaxNode header;
    SyntaxNodeSlice cases; /* SyntaxMatchCase, count >= 1 */
    const SyntaxBlockStmt *body;
} SyntaxMatchArm;

typedef struct SyntaxMatchStmt {
    SyntaxNode header;
    const SyntaxNode *expression;
    SyntaxNodeSlice arms; /* SyntaxMatchArm, count >= 1 */
    const SyntaxBlockStmt *else_branch; /* NULL when omitted */
} SyntaxMatchStmt;

typedef struct SyntaxWhileStmt {
    SyntaxNode header;
    const SyntaxNode *condition;
    const SyntaxBlockStmt *body;
} SyntaxWhileStmt;

typedef struct SyntaxBreakStmt {
    SyntaxNode header;
} SyntaxBreakStmt;

typedef struct SyntaxContinueStmt {
    SyntaxNode header;
} SyntaxContinueStmt;

typedef struct SyntaxReturnStmt {
    SyntaxNode header;
    const SyntaxNode *value;
} SyntaxReturnStmt;

typedef struct SyntaxDeferStmt {
    SyntaxNode header;
    const SyntaxNode *statement;
} SyntaxDeferStmt;

typedef struct SyntaxExprStmt {
    SyntaxNode header;
    const SyntaxNode *expression;
} SyntaxExprStmt;

typedef struct SyntaxReferenceType {
    SyntaxNode header;
    SyntaxReferenceModifier modifier;
    const SyntaxNode *referenced_type;
} SyntaxReferenceType;

typedef struct SyntaxArrayType {
    SyntaxNode header;
    const SyntaxNode *length;
    const SyntaxNode *element_type;
} SyntaxArrayType;

typedef struct SyntaxFuncType {
    SyntaxNode header;
    SyntaxNodeSlice parameter_types;
    const SyntaxIdentifier *calling_convention;
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type;
} SyntaxFuncType;

typedef struct SyntaxBuiltinExpr {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice arguments; // TypeOrExpr
} SyntaxBuiltinExpr;

typedef struct SyntaxUnaryExpr {
    SyntaxNode header;
    SyntaxOperator op;
    const SyntaxNode *operand;
} SyntaxUnaryExpr;

typedef struct SyntaxBinaryExpr {
    SyntaxNode header;
    const SyntaxNode *left;
    SyntaxOperator op;
    Span op_span;
    const SyntaxNode *right;
} SyntaxBinaryExpr;

typedef struct SyntaxIsExpr {
    SyntaxNode header;
    const SyntaxNode *expression;
    Span op_span;
    const SyntaxIdentifier *case_name;
} SyntaxIsExpr;

typedef struct SyntaxAsExpr {
    SyntaxNode header;
    const SyntaxNode *expression;
    Span op_span;
    const SyntaxIdentifier *case_name;
} SyntaxAsExpr;

typedef struct SyntaxDotExpr {
    SyntaxNode header;
    const SyntaxNode *expression;
    const SyntaxIdentifier *member;
} SyntaxDotExpr;

typedef struct SyntaxCallExpr {
    SyntaxNode header;
    const SyntaxNode *callee;
    Span op_span;
    SyntaxNodeSlice arguments;
} SyntaxCallExpr;

typedef struct SyntaxMethodCallExpr {
    SyntaxNode header;
    const SyntaxNode *receiver;
    Span arrow_span;
    const SyntaxNameSegment *method;
    Span op_span;
    SyntaxNodeSlice arguments;
} SyntaxMethodCallExpr;

typedef struct SyntaxIndexExpr {
    SyntaxNode header;
    const SyntaxNode *expression;
    Span op_span;
    const SyntaxNode *index;
} SyntaxIndexExpr;

typedef struct SyntaxParenthesizedExpr {
    SyntaxNode header;
    const SyntaxNode *expression;
} SyntaxParenthesizedExpr;

typedef struct SyntaxCompositeLiteralExpr {
    SyntaxNode header;
    const SyntaxNode *type;
    SyntaxNodeSlice elements;
} SyntaxCompositeLiteralExpr;

typedef struct SyntaxNamedElement {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    const SyntaxNode *value;
} SyntaxNamedElement;

typedef struct SyntaxIntegerLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxIntegerLiteralExpr;

typedef struct SyntaxFloatLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxFloatLiteralExpr;

typedef struct SyntaxByteLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxByteLiteralExpr;

typedef struct SyntaxRuneLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxRuneLiteralExpr;

typedef struct SyntaxStringLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxStringLiteralExpr;

typedef enum SyntaxDiagnosticCode {
    SYNTAX_ERROR_INVALID_UTF8 = 1,
    SYNTAX_ERROR_EMBEDDED_NUL = 2,
    SYNTAX_ERROR_INVALID_CHARACTER = 3,
    SYNTAX_ERROR_INVALID_AT_ADJACENCY = 4,
    SYNTAX_ERROR_INVALID_NUMBER = 100,
    SYNTAX_ERROR_INVALID_NUMERIC_PREFIX = 101,
    SYNTAX_ERROR_MISSING_DIGITS = 102,
    SYNTAX_ERROR_INVALID_DIGIT = 103,
    SYNTAX_ERROR_LEADING_ZERO = 104,
    SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR = 105,
    SYNTAX_ERROR_INVALID_EXPONENT = 106,
    SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX = 107,
    SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY = 108,
    SYNTAX_ERROR_UNTERMINATED_RUNE = 200,
    SYNTAX_ERROR_EMPTY_RUNE = 201,
    SYNTAX_ERROR_MULTIPLE_RUNE_VALUES = 202,
    SYNTAX_ERROR_UNTERMINATED_STRING = 203,
    SYNTAX_ERROR_INVALID_ESCAPE = 204,
    SYNTAX_ERROR_INVALID_HEX_ESCAPE = 205,
    SYNTAX_ERROR_INVALID_UNICODE_ESCAPE = 206,
    SYNTAX_ERROR_INVALID_UNICODE_SCALAR = 207,
    SYNTAX_ERROR_UNTERMINATED_BYTE = 208,
    SYNTAX_ERROR_EMPTY_BYTE = 209,
    SYNTAX_ERROR_MULTIPLE_BYTE_VALUES = 210,
    SYNTAX_ERROR_NON_ASCII_BYTE = 211,
    SYNTAX_ERROR_UNEXPECTED_TOKEN = 300,
    SYNTAX_ERROR_UNEXPECTED_EOF = 301,
    SYNTAX_ERROR_EXPECTED_IDENTIFIER = 302,
    SYNTAX_ERROR_EXPECTED_SEMICOLON = 303,
    SYNTAX_ERROR_EXPECTED_COLON = 304,
    SYNTAX_ERROR_EXPECTED_COMMA = 305,
    SYNTAX_ERROR_EXPECTED_EQUAL = 306,
    SYNTAX_ERROR_EXPECTED_LEFT_PAREN = 307,
    SYNTAX_ERROR_EXPECTED_RIGHT_PAREN = 308,
    SYNTAX_ERROR_EXPECTED_LEFT_BRACKET = 309,
    SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET = 310,
    SYNTAX_ERROR_EXPECTED_LEFT_BRACE = 311,
    SYNTAX_ERROR_EXPECTED_RIGHT_BRACE = 312,
    SYNTAX_ERROR_EXPECTED_DOUBLE_COLON = 313,
    SYNTAX_ERROR_EXPECTED_DECLARATION = 400,
    SYNTAX_ERROR_EXPECTED_GENERIC_PARAMETER = 401,
    SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT = 402,
    SYNTAX_ERROR_EXPECTED_TYPE = 500,
    SYNTAX_ERROR_EXPECTED_TYPE_OR_EXPR = 501,
    SYNTAX_ERROR_EXPECTED_EXPRESSION = 600,
    SYNTAX_ERROR_CHAINED_COMPARISON = 601,
    SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS = 602,
    SYNTAX_ERROR_TRAILING_COMMA = 603,
    SYNTAX_ERROR_EXPECTED_STATEMENT = 700,
    SYNTAX_ERROR_NESTING_TOO_DEEP = 800,
} SyntaxDiagnosticCode;

typedef struct SyntaxParseResult {
    const SyntaxProgram *program;
    DiagnosticSlice diagnostics;
} SyntaxParseResult;

SyntaxParseResult ae_syntax_parse(
    const Source *source,
    Arena *result_arena
);

SyntaxParseResult ae_syntax_parse_ex(
    const Source *source,
    bool collect_comments,
    Arena *result_arena
);

#endif
