#pragma once

#include "modules/gdscript/gdscript_parser.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/string/string_builder.h"
#include "core/string/translation_server.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

#include <atomic>
#include <cstdint>
#include <memory>

namespace AegisNativeJIT {

constexpr const char *ABI_VERSION = "aegis_abi_v5";

struct Vec2 {
	double x;
	double y;
};

struct Vec3 {
	double x;
	double y;
	double z;
};

struct Slice {
	void *ptr;
	int64_t size;
};

union Value {
	int64_t i;
	double f;
	uint8_t b;
	Vec2 v2;
	Vec3 v3;
	Slice sl;
};
static_assert(sizeof(Vec2) == 16 && sizeof(Vec3) == 24 && sizeof(Slice) == 16 && sizeof(Value) == 24, "AegisNativeJIT ABI layout mismatch");

using EntryFn = void (*)(const Value *p_args, Value *r_ret);

struct CompiledUnit {
	EntryFn fn = nullptr;
	void *lib_handle = nullptr;
};

inline String _platform_tag() {
	const String os_name = OS::get_singleton()->get_name().to_lower().replace(" ", "_");
	const String arch = Engine::get_singleton()->get_architecture_name().to_lower();
	return os_name + "_" + arch;
}

inline bool _is_packed_array(Variant::Type p_t) {
	switch (p_t) {
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
		case Variant::PACKED_VECTOR2_ARRAY:
		case Variant::PACKED_VECTOR3_ARRAY:
			return true;
		default:
			return false;
	}
}

inline bool _is_supported_type(const GDScriptParser::DataType &p_type, bool p_allow_void) {
	if (!p_type.is_set() || !p_type.is_hard_type() || p_type.kind != GDScriptParser::DataType::BUILTIN) {
		return false;
	}
	switch (p_type.builtin_type) {
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::BOOL:
		case Variant::VECTOR2:
		case Variant::VECTOR3:
			return true;
		case Variant::PACKED_INT32_ARRAY:
		case Variant::PACKED_INT64_ARRAY:
		case Variant::PACKED_FLOAT32_ARRAY:
		case Variant::PACKED_FLOAT64_ARRAY:
		case Variant::PACKED_VECTOR2_ARRAY:
		case Variant::PACKED_VECTOR3_ARRAY:
			return !p_allow_void;
		case Variant::NIL:
			return p_allow_void;
		default:
			return false;
	}
}

inline String _cpp_type(Variant::Type p_t) {
	switch (p_t) {
		case Variant::INT:
			return "int64_t";
		case Variant::FLOAT:
			return "double";
		case Variant::BOOL:
			return "bool";
		case Variant::VECTOR2:
			return "AegisVec2";
		case Variant::VECTOR3:
			return "AegisVec3";
		case Variant::PACKED_INT32_ARRAY:
			return "AegisSlice<int32_t>";
		case Variant::PACKED_INT64_ARRAY:
			return "AegisSlice<int64_t>";
		case Variant::PACKED_FLOAT32_ARRAY:
			return "AegisSlice<float>";
		case Variant::PACKED_FLOAT64_ARRAY:
			return "AegisSlice<double>";
		case Variant::PACKED_VECTOR2_ARRAY:
			return "AegisSlice<AegisPackedVec2>";
		case Variant::PACKED_VECTOR3_ARRAY:
			return "AegisSlice<AegisPackedVec3>";
		default:
			return "void";
	}
}

inline String _union_field(Variant::Type p_t) {
	switch (p_t) {
		case Variant::INT:
			return "i";
		case Variant::FLOAT:
			return "f";
		case Variant::BOOL:
			return "b";
		case Variant::VECTOR2:
			return "v2";
		case Variant::VECTOR3:
			return "v3";
		default:
			return "sl";
	}
}

inline String _slice_unpack_expr(Variant::Type p_t, const String &p_slot) {
	return _cpp_type(p_t) + "::from_raw(" + p_slot + ".sl.ptr, " + p_slot + ".sl.size)";
}

inline void _collect_written_params_expr(const GDScriptParser::ExpressionNode *p_expr, uint64_t &r_mask, const HashMap<StringName, int> &p_param_index) {
	if (!p_expr) {
		return;
	}
	if (p_expr->type == GDScriptParser::Node::ASSIGNMENT) {
		const auto *as = static_cast<const GDScriptParser::AssignmentNode *>(p_expr);
		if (as->assignee && as->assignee->type == GDScriptParser::Node::SUBSCRIPT) {
			const GDScriptParser::ExpressionNode *root = static_cast<const GDScriptParser::SubscriptNode *>(as->assignee)->base;
			while (root && root->type == GDScriptParser::Node::SUBSCRIPT) {
				root = static_cast<const GDScriptParser::SubscriptNode *>(root)->base;
			}
			if (root && root->type == GDScriptParser::Node::IDENTIFIER) {
				const auto *id = static_cast<const GDScriptParser::IdentifierNode *>(root);
				if (const int *idx = p_param_index.getptr(id->name)) {
					if (*idx >= 0 && *idx < 64) {
						r_mask |= (uint64_t(1) << *idx);
					}
				}
			}
		}
		_collect_written_params_expr(as->assignee, r_mask, p_param_index);
		_collect_written_params_expr(as->assigned_value, r_mask, p_param_index);
		return;
	}
	if (p_expr->type == GDScriptParser::Node::CALL) {
		const auto *call = static_cast<const GDScriptParser::CallNode *>(p_expr);
		for (const GDScriptParser::ExpressionNode *arg : call->arguments) {
			if (arg && arg->type == GDScriptParser::Node::IDENTIFIER) {
				const auto *id = static_cast<const GDScriptParser::IdentifierNode *>(arg);
				if (const int *idx = p_param_index.getptr(id->name)) {
					if (*idx >= 0 && *idx < 64) {
						r_mask |= (uint64_t(1) << *idx);
					}
				}
			}
			_collect_written_params_expr(arg, r_mask, p_param_index);
		}
		return;
	}
	if (p_expr->type == GDScriptParser::Node::BINARY_OPERATOR) {
		const auto *bin = static_cast<const GDScriptParser::BinaryOpNode *>(p_expr);
		_collect_written_params_expr(bin->left_operand, r_mask, p_param_index);
		_collect_written_params_expr(bin->right_operand, r_mask, p_param_index);
		return;
	}
	if (p_expr->type == GDScriptParser::Node::UNARY_OPERATOR) {
		_collect_written_params_expr(static_cast<const GDScriptParser::UnaryOpNode *>(p_expr)->operand, r_mask, p_param_index);
		return;
	}
	if (p_expr->type == GDScriptParser::Node::TERNARY_OPERATOR) {
		const auto *ter = static_cast<const GDScriptParser::TernaryOpNode *>(p_expr);
		_collect_written_params_expr(ter->condition, r_mask, p_param_index);
		_collect_written_params_expr(ter->true_expr, r_mask, p_param_index);
		_collect_written_params_expr(ter->false_expr, r_mask, p_param_index);
		return;
	}
	if (p_expr->type == GDScriptParser::Node::SUBSCRIPT) {
		const auto *sub = static_cast<const GDScriptParser::SubscriptNode *>(p_expr);
		_collect_written_params_expr(sub->base, r_mask, p_param_index);
		_collect_written_params_expr(sub->index, r_mask, p_param_index);
		return;
	}
	if (p_expr->type == GDScriptParser::Node::CAST) {
		_collect_written_params_expr(static_cast<const GDScriptParser::CastNode *>(p_expr)->operand, r_mask, p_param_index);
	}
}

inline void _collect_written_params_suite(const GDScriptParser::SuiteNode *p_suite, uint64_t &r_mask, const HashMap<StringName, int> &p_param_index) {
	if (!p_suite) {
		return;
	}
	for (const GDScriptParser::Node *st : p_suite->statements) {
		switch (st->type) {
			case GDScriptParser::Node::VARIABLE:
				_collect_written_params_expr(static_cast<const GDScriptParser::VariableNode *>(st)->initializer, r_mask, p_param_index);
				break;
			case GDScriptParser::Node::IF: {
				const auto *n = static_cast<const GDScriptParser::IfNode *>(st);
				_collect_written_params_expr(n->condition, r_mask, p_param_index);
				_collect_written_params_suite(n->true_block, r_mask, p_param_index);
				_collect_written_params_suite(n->false_block, r_mask, p_param_index);
			} break;
			case GDScriptParser::Node::WHILE: {
				const auto *n = static_cast<const GDScriptParser::WhileNode *>(st);
				_collect_written_params_expr(n->condition, r_mask, p_param_index);
				_collect_written_params_suite(n->loop, r_mask, p_param_index);
			} break;
			case GDScriptParser::Node::FOR: {
				const auto *n = static_cast<const GDScriptParser::ForNode *>(st);
				_collect_written_params_expr(n->list, r_mask, p_param_index);
				_collect_written_params_suite(n->loop, r_mask, p_param_index);
			} break;
			case GDScriptParser::Node::RETURN:
				_collect_written_params_expr(static_cast<const GDScriptParser::ReturnNode *>(st)->return_value, r_mask, p_param_index);
				break;
			default:
				if (st->is_expression()) {
					_collect_written_params_expr(static_cast<const GDScriptParser::ExpressionNode *>(st), r_mask, p_param_index);
				}
				break;
		}
	}
}

inline uint64_t compute_param_write_mask(const GDScriptParser::FunctionNode *p_func, const GDScriptParser::ClassNode *p_owner_class) {
	if (!p_func) {
		return ~uint64_t(0);
	}
	HashMap<StringName, int> param_index;
	for (uint32_t i = 0; i < p_func->parameters.size(); i++) {
		param_index.insert(p_func->parameters[i]->identifier->name, int(i));
	}
	uint64_t mask = 0;
	_collect_written_params_suite(p_func->body, mask, param_index);
	(void)p_owner_class;
	return mask;
}
struct Emitter {
	StringBuilder out;
	int temp_counter = 0;
	int failed_line = -1;
	String failed_detail;
	const HashSet<StringName> *peer_native_fns = nullptr;

	bool fail_at(int p_line, const String &p_detail) {
		if (p_line >= 0) {
			failed_line = p_line;
		}
		if (failed_detail.is_empty()) {
			failed_detail = p_detail;
		}
		return false;
	}

	bool emit_expr(const GDScriptParser::ExpressionNode *p_expr, String &r_code) {
		if (!p_expr) {
			return fail_at(-1, "null expression");
		}
		if (p_expr->is_constant) {
			const Variant &v = p_expr->reduced_value;
			switch (v.get_type()) {
				case Variant::INT:
					r_code = "INT64_C(" + String::num_int64(int64_t(v)) + ")";
					return true;
				case Variant::FLOAT:
					r_code = String::num(double(v), 17);
					return true;
				case Variant::BOOL:
					r_code = bool(v) ? "true" : "false";
					return true;
				default:
					return fail_at(p_expr->start_line, vformat("unsupported constant type '%s'", Variant::get_type_name(v.get_type())));
			}
		}

		switch (p_expr->type) {
			case GDScriptParser::Node::LITERAL: {
				const auto *lit = static_cast<const GDScriptParser::LiteralNode *>(p_expr);
				switch (lit->value.get_type()) {
					case Variant::INT:
						r_code = "INT64_C(" + String::num_int64(int64_t(lit->value)) + ")";
						return true;
					case Variant::FLOAT:
						r_code = String::num(double(lit->value), 17);
						return true;
					case Variant::BOOL:
						r_code = bool(lit->value) ? "true" : "false";
						return true;
					default:
						return fail_at(p_expr->start_line, vformat("unsupported literal type '%s'", Variant::get_type_name(lit->value.get_type())));
				}
			}
			case GDScriptParser::Node::IDENTIFIER: {
				const auto *id = static_cast<const GDScriptParser::IdentifierNode *>(p_expr);
				if (id->source != GDScriptParser::IdentifierNode::FUNCTION_PARAMETER &&
						id->source != GDScriptParser::IdentifierNode::LOCAL_VARIABLE &&
						id->source != GDScriptParser::IdentifierNode::LOCAL_ITERATOR) {
					return fail_at(p_expr->start_line, vformat("unsupported identifier '%s' (must be parameter, local var, or loop iterator)", String(id->name)));
				}
				r_code = "v_" + String(id->name);
				return true;
			}
			case GDScriptParser::Node::UNARY_OPERATOR: {
				const auto *un = static_cast<const GDScriptParser::UnaryOpNode *>(p_expr);
				String sub;
				if (!emit_expr(un->operand, sub)) {
					return false;
				}
				switch (un->operation) {
					case GDScriptParser::UnaryOpNode::OP_POSITIVE:
						r_code = "(+" + sub + ")";
						return true;
					case GDScriptParser::UnaryOpNode::OP_NEGATIVE:
						r_code = "(-" + sub + ")";
						return true;
					case GDScriptParser::UnaryOpNode::OP_LOGIC_NOT:
						r_code = "(!" + sub + ")";
						return true;
					case GDScriptParser::UnaryOpNode::OP_COMPLEMENT:
						r_code = "(~" + sub + ")";
						return true;
				}
				return false;
			}
			case GDScriptParser::Node::TERNARY_OPERATOR: {
				const auto *ter = static_cast<const GDScriptParser::TernaryOpNode *>(p_expr);
				String cond, t_expr, f_expr;
				if (!emit_expr(ter->condition, cond) || !emit_expr(ter->true_expr, t_expr) || !emit_expr(ter->false_expr, f_expr)) {
					return false;
				}
				r_code = "((" + cond + ") ? (" + t_expr + ") : (" + f_expr + "))";
				return true;
			}
			case GDScriptParser::Node::BINARY_OPERATOR: {
				const auto *bin = static_cast<const GDScriptParser::BinaryOpNode *>(p_expr);
				String lhs, rhs;
				if (!emit_expr(bin->left_operand, lhs) || !emit_expr(bin->right_operand, rhs)) {
					return false;
				}
				const char *op = nullptr;
				switch (bin->operation) {
					case GDScriptParser::BinaryOpNode::OP_ADDITION:
						op = "+";
						break;
					case GDScriptParser::BinaryOpNode::OP_SUBTRACTION:
						op = "-";
						break;
					case GDScriptParser::BinaryOpNode::OP_MULTIPLICATION:
						op = "*";
						break;
					case GDScriptParser::BinaryOpNode::OP_DIVISION:
						op = "/";
						break;
					case GDScriptParser::BinaryOpNode::OP_MODULO:
						op = "%";
						break;
					case GDScriptParser::BinaryOpNode::OP_BIT_LEFT_SHIFT:
						op = "<<";
						break;
					case GDScriptParser::BinaryOpNode::OP_BIT_RIGHT_SHIFT:
						op = ">>";
						break;
					case GDScriptParser::BinaryOpNode::OP_BIT_AND:
						op = "&";
						break;
					case GDScriptParser::BinaryOpNode::OP_BIT_OR:
						op = "|";
						break;
					case GDScriptParser::BinaryOpNode::OP_BIT_XOR:
						op = "^";
						break;
					case GDScriptParser::BinaryOpNode::OP_LOGIC_AND:
						op = "&&";
						break;
					case GDScriptParser::BinaryOpNode::OP_LOGIC_OR:
						op = "||";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_EQUAL:
						op = "==";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_NOT_EQUAL:
						op = "!=";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_LESS:
						op = "<";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_LESS_EQUAL:
						op = "<=";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_GREATER:
						op = ">";
						break;
					case GDScriptParser::BinaryOpNode::OP_COMP_GREATER_EQUAL:
						op = ">=";
						break;
					default:
						return fail_at(p_expr->start_line, "unsupported binary operator");
				}
				r_code = "(" + lhs + " " + op + " " + rhs + ")";
				return true;
			}
			case GDScriptParser::Node::SUBSCRIPT: {
				const auto *sub = static_cast<const GDScriptParser::SubscriptNode *>(p_expr);
				String base_code;
				if (!emit_expr(sub->base, base_code)) {
					return false;
				}
				if (sub->is_attribute && sub->attribute) {
					const StringName attr = sub->attribute->name;
					if (attr == SNAME("x") || attr == SNAME("y") || attr == SNAME("z")) {
						r_code = "(" + base_code + "." + String(attr) + ")";
						return true;
					}
					return fail_at(p_expr->start_line, vformat("unsupported attribute '.%s'", String(attr)));
				}
				String idx_code;
				if (!emit_expr(sub->index, idx_code)) {
					return false;
				}
				r_code = base_code + ".at(" + idx_code + ")";
				return true;
			}
			case GDScriptParser::Node::CAST: {
				const auto *c = static_cast<const GDScriptParser::CastNode *>(p_expr);
				if (!c->cast_type) {
					return false;
				}
				const GDScriptParser::DataType &cast_type = c->cast_type->resolved_type;
				String sub;
				if (!emit_expr(c->operand, sub) || !_is_supported_type(cast_type, false)) {
					return false;
				}
				r_code = "static_cast<" + _cpp_type(cast_type.builtin_type) + ">(" + sub + ")";
				return true;
			}
			case GDScriptParser::Node::CALL: {
				const auto *call = static_cast<const GDScriptParser::CallNode *>(p_expr);
				if (call->is_super) {
					return false;
				}
				if (call->callee && call->callee->type == GDScriptParser::Node::SUBSCRIPT) {
					const auto *sub = static_cast<const GDScriptParser::SubscriptNode *>(call->callee);
					if (sub->is_attribute && sub->attribute) {
						String base_code;
						if (!emit_expr(sub->base, base_code)) {
							return false;
						}
						const StringName m = sub->attribute->name;
						if (m == SNAME("size") && call->arguments.is_empty()) {
							r_code = base_code + ".size";
							return true;
						}
						if ((m == SNAME("length") || m == SNAME("length_squared") || m == SNAME("normalized")) && call->arguments.is_empty()) {
							r_code = base_code + "." + String(m) + "()";
							return true;
						}
						if ((m == SNAME("dot") || m == SNAME("cross") || m == SNAME("distance_to")) && call->arguments.size() == 1) {
							String a0;
							if (!emit_expr(call->arguments[0], a0)) {
								return false;
							}
							r_code = base_code + "." + String(m) + "(" + a0 + ")";
							return true;
						}
					}
					return fail_at(p_expr->start_line, "unsupported method call");
				}

				const StringName fn = call->function_name;
				if (peer_native_fns && peer_native_fns->has(fn)) {
					String joined;
					for (uint32_t i = 0; i < call->arguments.size(); i++) {
						String a;
						if (!emit_expr(call->arguments[i], a)) {
							return false;
						}
						if (i > 0) {
							joined += ", ";
						}
						joined += a;
					}
					r_code = "fn_" + String(fn) + "(" + joined + ")";
					return true;
				}
				if (fn == SNAME("int") && call->arguments.size() == 1) {
					String a0;
					if (!emit_expr(call->arguments[0], a0)) {
						return false;
					}
					r_code = "static_cast<int64_t>(" + a0 + ")";
					return true;
				}
				if (fn == SNAME("float") && call->arguments.size() == 1) {
					String a0;
					if (!emit_expr(call->arguments[0], a0)) {
						return false;
					}
					r_code = "static_cast<double>(" + a0 + ")";
					return true;
				}
				if (fn == SNAME("Vector2") && call->arguments.size() == 2) {
					String ax, ay;
					if (!emit_expr(call->arguments[0], ax) || !emit_expr(call->arguments[1], ay)) {
						return false;
					}
					r_code = "AegisVec2{static_cast<double>(" + ax + "), static_cast<double>(" + ay + ")}";
					return true;
				}
				if (fn == SNAME("Vector3") && call->arguments.size() == 3) {
					String ax, ay, az;
					if (!emit_expr(call->arguments[0], ax) || !emit_expr(call->arguments[1], ay) || !emit_expr(call->arguments[2], az)) {
						return false;
					}
					r_code = "AegisVec3{static_cast<double>(" + ax + "), static_cast<double>(" + ay + "), static_cast<double>(" + az + ")}";
					return true;
				}
				if (call->arguments.size() == 1 && (fn == SNAME("sin") || fn == SNAME("cos") || fn == SNAME("sqrt") || fn == SNAME("floor") || fn == SNAME("ceil") || fn == SNAME("round"))) {
					String a0;
					if (!emit_expr(call->arguments[0], a0)) {
						return false;
					}
					r_code = "std::" + String(fn) + "(static_cast<double>(" + a0 + "))";
					return true;
				}
				if (call->arguments.size() == 1 && fn == SNAME("abs")) {
					String a0;
					if (!emit_expr(call->arguments[0], a0)) {
						return false;
					}
					r_code = "aegis_abs(" + a0 + ")";
					return true;
				}
				if (call->arguments.size() == 2 && (fn == SNAME("pow") || fn == SNAME("atan2"))) {
					String a0, a1;
					if (!emit_expr(call->arguments[0], a0) || !emit_expr(call->arguments[1], a1)) {
						return false;
					}
					r_code = "std::" + String(fn) + "(static_cast<double>(" + a0 + "), static_cast<double>(" + a1 + "))";
					return true;
				}
				auto is_scalar_num = [](const GDScriptParser::ExpressionNode *p_arg) -> bool {
					if (!p_arg || !p_arg->type_constraint.is_set()) {
						return false;
					}
					const Variant::Type t = p_arg->type_constraint.builtin_type;
					return t == Variant::INT || t == Variant::FLOAT;
				};
				if (call->arguments.size() == 2 && (fn == SNAME("min") || fn == SNAME("max"))) {
					if (!is_scalar_num(call->arguments[0]) || !is_scalar_num(call->arguments[1])) {
						return fail_at(p_expr->start_line, vformat("'%s()' only supports int/float arguments", String(fn)));
					}
					String a0, a1;
					if (!emit_expr(call->arguments[0], a0) || !emit_expr(call->arguments[1], a1)) {
						return false;
					}
					r_code = "aegis_" + String(fn) + "(" + a0 + ", " + a1 + ")";
					return true;
				}
				if (call->arguments.size() == 3 && (fn == SNAME("clamp") || fn == SNAME("lerp"))) {
					if (!is_scalar_num(call->arguments[0]) || !is_scalar_num(call->arguments[1]) || !is_scalar_num(call->arguments[2])) {
						return fail_at(p_expr->start_line, vformat("'%s()' only supports int/float arguments", String(fn)));
					}
					String a0, a1, a2;
					if (!emit_expr(call->arguments[0], a0) || !emit_expr(call->arguments[1], a1) || !emit_expr(call->arguments[2], a2)) {
						return false;
					}
					r_code = "aegis_" + String(fn) + "(" + a0 + ", " + a1 + ", " + a2 + ")";
					return true;
				}
				return fail_at(p_expr->start_line, vformat("unsupported function call '%s()'", String(fn)));
			}
			case GDScriptParser::Node::ASSIGNMENT: {
				const auto *as = static_cast<const GDScriptParser::AssignmentNode *>(p_expr);
				if (as->assignee->type != GDScriptParser::Node::IDENTIFIER && as->assignee->type != GDScriptParser::Node::SUBSCRIPT) {
					return false;
				}
				String lhs, rhs;
				if (!emit_expr(as->assignee, lhs) || !emit_expr(as->assigned_value, rhs)) {
					return false;
				}
				const char *op = nullptr;
				switch (as->operation) {
					case GDScriptParser::AssignmentNode::OP_NONE:
						op = "=";
						break;
					case GDScriptParser::AssignmentNode::OP_ADDITION:
						op = "+=";
						break;
					case GDScriptParser::AssignmentNode::OP_SUBTRACTION:
						op = "-=";
						break;
					case GDScriptParser::AssignmentNode::OP_MULTIPLICATION:
						op = "*=";
						break;
					case GDScriptParser::AssignmentNode::OP_DIVISION:
						op = "/=";
						break;
					case GDScriptParser::AssignmentNode::OP_MODULO:
						op = "%=";
						break;
					default:
						return fail_at(p_expr->start_line, "unsupported compound assignment operator");
				}
				r_code = lhs + " " + op + " " + rhs;
				return true;
			}
			default:
				return fail_at(p_expr->start_line, vformat("unsupported expression node (%d)", int(p_expr->type)));
		}
	}
	bool emit_suite(const GDScriptParser::SuiteNode *p_suite, Variant::Type p_ret_type) {
		if (!p_suite) {
			return false;
		}
		for (const GDScriptParser::Node *st : p_suite->statements) {
			failed_line = st->start_line;
			switch (st->type) {
				case GDScriptParser::Node::PASS:
					break;
				case GDScriptParser::Node::BREAK:
					out += "break;\n";
					break;
				case GDScriptParser::Node::CONTINUE:
					out += "continue;\n";
					break;
				case GDScriptParser::Node::VARIABLE: {
					const auto *var = static_cast<const GDScriptParser::VariableNode *>(st);
					const GDScriptParser::DataType var_type = var->type_constraint;
					if (!_is_supported_type(var_type, false)) {
						return fail_at(st->start_line, vformat("unsupported local variable type for '%s'", String(var->identifier->name)));
					}
					String init = "{}";
					if (var->initializer && !emit_expr(var->initializer, init)) {
						return false;
					}
					out += _cpp_type(var_type.builtin_type) + " v_" + String(var->identifier->name) + " = " + init + ";\n";
				} break;
				case GDScriptParser::Node::IF: {
					const auto *n = static_cast<const GDScriptParser::IfNode *>(st);
					String cond;
					if (!emit_expr(n->condition, cond)) {
						return false;
					}
					out += "if (" + cond + ") {\n";
					if (!emit_suite(n->true_block, p_ret_type)) {
						return false;
					}
					out += "}\n";
					if (n->false_block) {
						out += "else {\n";
						if (!emit_suite(n->false_block, p_ret_type)) {
							return false;
						}
						out += "}\n";
					}
				} break;
				case GDScriptParser::Node::WHILE: {
					const auto *n = static_cast<const GDScriptParser::WhileNode *>(st);
					String cond;
					if (!emit_expr(n->condition, cond)) {
						return false;
					}
					out += "while (" + cond + ") {\n";
					if (!emit_suite(n->loop, p_ret_type)) {
						return false;
					}
					out += "}\n";
				} break;
				case GDScriptParser::Node::FOR: {
					const auto *n = static_cast<const GDScriptParser::ForNode *>(st);
					if (!n->variable || !n->list || n->list->type != GDScriptParser::Node::CALL) {
						return false;
					}
					const auto *call = static_cast<const GDScriptParser::CallNode *>(n->list);
					if (call->function_name != SNAME("range") || call->arguments.is_empty() || call->arguments.size() > 3) {
						return false;
					}
					String r_from = "INT64_C(0)";
					String r_to;
					String r_step = "INT64_C(1)";
					if (call->arguments.size() == 1) {
						if (!emit_expr(call->arguments[0], r_to)) {
							return false;
						}
					} else if (call->arguments.size() == 2) {
						if (!emit_expr(call->arguments[0], r_from) || !emit_expr(call->arguments[1], r_to)) {
							return false;
						}
					} else {
						if (!emit_expr(call->arguments[0], r_from) || !emit_expr(call->arguments[1], r_to) || !emit_expr(call->arguments[2], r_step)) {
							return false;
						}
					}
					int tid = temp_counter++;
					String to_var = "_to_" + itos(tid);
					String step_var = "_step_" + itos(tid);
					String it_var = "v_" + String(n->variable->name);
					out += "const int64_t " + to_var + " = " + r_to + ";\n";
					out += "const int64_t " + step_var + " = " + r_step + ";\n";
					out += "for (int64_t " + it_var + " = " + r_from + "; " + step_var + " != 0 && (" + step_var + " > 0 ? " + it_var + " < " + to_var + " : " + it_var + " > " + to_var + "); " + it_var + " += " + step_var + ") {\n";
					if (!emit_suite(n->loop, p_ret_type)) {
						return false;
					}
					out += "}\n";
				} break;
				case GDScriptParser::Node::RETURN: {
					const auto *n = static_cast<const GDScriptParser::ReturnNode *>(st);
					if (p_ret_type == Variant::NIL) {
						out += "return;\n";
					} else {
						String val;
						if (!n->return_value || !emit_expr(n->return_value, val)) {
							return false;
						}
						out += "return " + val + ";\n";
					}
				} break;
				default: {
					if (!st->is_expression()) {
						return fail_at(st->start_line, vformat("unsupported statement node (%d)", int(st->type)));
					}
					String code;
					if (!emit_expr(static_cast<const GDScriptParser::ExpressionNode *>(st), code)) {
						return false;
					}
					out += code + ";\n";
				} break;
			}
		}
		return true;
	}
};

inline GDScriptParser::DataType _resolve_param_type(const GDScriptParser::ParameterNode *p_param) {
	if (!p_param) {
		return GDScriptParser::DataType();
	}
	return p_param->type_constraint;
}

inline bool _validate_signature(const GDScriptParser::FunctionNode *p_func, String &r_err) {
	if (!p_func || !p_func->is_static || p_func->is_vararg() || p_func->is_coroutine || !p_func->body) {
		r_err = TTR("Requires a non-vararg, non-coroutine static func.");
		return false;
	}
	if (!_is_supported_type(p_func->return_type_constraint, true)) {
		r_err = TTR("Unsupported return type.");
		return false;
	}
	for (const GDScriptParser::ParameterNode *param : p_func->parameters) {
		const GDScriptParser::DataType param_type = _resolve_param_type(param);
		if (!_is_supported_type(param_type, false) || param->initializer != nullptr) {
			r_err = vformat(TTR("Parameter '%s' must have an explicit supported type without default value."), String(param->identifier->name));
			return false;
		}
	}
	return true;
}

inline String _cpp_prelude() {
	String s;
	s += "#ifndef AEGIS_PRELUDE_INCLUDED\n";
	s += "#define AEGIS_PRELUDE_INCLUDED\n";
	s += "#include <cmath>\n#include <cstdint>\n";
	s += "struct AegisVec2 {\n";
	s += "  double x, y;\n";
	s += "  AegisVec2 operator+(const AegisVec2 &r) const { return {x + r.x, y + r.y}; }\n";
	s += "  AegisVec2 operator-(const AegisVec2 &r) const { return {x - r.x, y - r.y}; }\n";
	s += "  AegisVec2 operator*(double s) const { return {x * s, y * s}; }\n";
	s += "  AegisVec2 operator/(double s) const { return {x / s, y / s}; }\n";
	s += "  AegisVec2 &operator+=(const AegisVec2 &r) { x += r.x; y += r.y; return *this; }\n";
	s += "  AegisVec2 &operator-=(const AegisVec2 &r) { x -= r.x; y -= r.y; return *this; }\n";
	s += "  double length_squared() const { return x * x + y * y; }\n";
	s += "  double length() const { return std::sqrt(length_squared()); }\n";
	s += "  AegisVec2 normalized() const { double l = length(); return l > 0.0 ? AegisVec2{x / l, y / l} : AegisVec2{0.0, 0.0}; }\n";
	s += "  double dot(const AegisVec2 &r) const { return x * r.x + y * r.y; }\n";
	s += "  double cross(const AegisVec2 &r) const { return x * r.y - y * r.x; }\n";
	s += "  double distance_to(const AegisVec2 &r) const { return (*this - r).length(); }\n";
	s += "};\n";
	s += "inline AegisVec2 operator*(double s, const AegisVec2 &r) { return {r.x * s, r.y * s}; }\n";
	s += "struct AegisVec3 {\n";
	s += "  double x, y, z;\n";
	s += "  AegisVec3 operator+(const AegisVec3 &r) const { return {x + r.x, y + r.y, z + r.z}; }\n";
	s += "  AegisVec3 operator-(const AegisVec3 &r) const { return {x - r.x, y - r.y, z - r.z}; }\n";
	s += "  AegisVec3 operator*(double s) const { return {x * s, y * s, z * s}; }\n";
	s += "  AegisVec3 operator/(double s) const { return {x / s, y / s, z / s}; }\n";
	s += "  AegisVec3 &operator+=(const AegisVec3 &r) { x += r.x; y += r.y; z += r.z; return *this; }\n";
	s += "  AegisVec3 &operator-=(const AegisVec3 &r) { x -= r.x; y -= r.y; z -= r.z; return *this; }\n";
	s += "  double length_squared() const { return x * x + y * y + z * z; }\n";
	s += "  double length() const { return std::sqrt(length_squared()); }\n";
	s += "  AegisVec3 normalized() const { double l = length(); return l > 0.0 ? AegisVec3{x / l, y / l, z / l} : AegisVec3{0.0, 0.0, 0.0}; }\n";
	s += "  double dot(const AegisVec3 &r) const { return x * r.x + y * r.y + z * r.z; }\n";
	s += "  AegisVec3 cross(const AegisVec3 &r) const { return {y * r.z - z * r.y, z * r.x - x * r.z, x * r.y - y * r.x}; }\n";
	s += "  double distance_to(const AegisVec3 &r) const { return (*this - r).length(); }\n";
	s += "};\n";
	s += "inline AegisVec3 operator*(double s, const AegisVec3 &r) { return {r.x * s, r.y * s, r.z * s}; }\n";
	s += "#ifdef AEGIS_REAL_T_IS_DOUBLE\nusing AegisReal = double;\n#else\nusing AegisReal = float;\n#endif\n";
	s += "struct AegisPackedVec2 {\n";
	s += "  AegisReal x, y;\n";
	s += "  operator AegisVec2() const { return {static_cast<double>(x), static_cast<double>(y)}; }\n";
	s += "  AegisPackedVec2 &operator=(const AegisVec2 &r) { x = static_cast<AegisReal>(r.x); y = static_cast<AegisReal>(r.y); return *this; }\n";
	s += "  AegisPackedVec2 &operator+=(const AegisVec2 &r) { x = static_cast<AegisReal>(double(x) + r.x); y = static_cast<AegisReal>(double(y) + r.y); return *this; }\n";
	s += "  AegisPackedVec2 &operator-=(const AegisVec2 &r) { x = static_cast<AegisReal>(double(x) - r.x); y = static_cast<AegisReal>(double(y) - r.y); return *this; }\n";
	s += "  AegisVec2 operator+(const AegisVec2 &r) const { return AegisVec2(*this) + r; }\n";
	s += "  AegisVec2 operator-(const AegisVec2 &r) const { return AegisVec2(*this) - r; }\n";
	s += "  AegisVec2 operator*(double sc) const { return AegisVec2(*this) * sc; }\n";
	s += "  AegisVec2 operator/(double sc) const { return AegisVec2(*this) / sc; }\n";
	s += "  double length_squared() const { return AegisVec2(*this).length_squared(); }\n";
	s += "  double length() const { return AegisVec2(*this).length(); }\n";
	s += "  AegisVec2 normalized() const { return AegisVec2(*this).normalized(); }\n";
	s += "  double dot(const AegisVec2 &r) const { return AegisVec2(*this).dot(r); }\n";
	s += "  double cross(const AegisVec2 &r) const { return AegisVec2(*this).cross(r); }\n";
	s += "  double distance_to(const AegisVec2 &r) const { return AegisVec2(*this).distance_to(r); }\n";
	s += "};\n";
	s += "struct AegisPackedVec3 {\n";
	s += "  AegisReal x, y, z;\n";
	s += "  operator AegisVec3() const { return {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)}; }\n";
	s += "  AegisPackedVec3 &operator=(const AegisVec3 &r) { x = static_cast<AegisReal>(r.x); y = static_cast<AegisReal>(r.y); z = static_cast<AegisReal>(r.z); return *this; }\n";
	s += "  AegisPackedVec3 &operator+=(const AegisVec3 &r) { x = static_cast<AegisReal>(double(x) + r.x); y = static_cast<AegisReal>(double(y) + r.y); z = static_cast<AegisReal>(double(z) + r.z); return *this; }\n";
	s += "  AegisPackedVec3 &operator-=(const AegisVec3 &r) { x = static_cast<AegisReal>(double(x) - r.x); y = static_cast<AegisReal>(double(y) - r.y); z = static_cast<AegisReal>(double(z) - r.z); return *this; }\n";
	s += "  AegisVec3 operator+(const AegisVec3 &r) const { return AegisVec3(*this) + r; }\n";
	s += "  AegisVec3 operator-(const AegisVec3 &r) const { return AegisVec3(*this) - r; }\n";
	s += "  AegisVec3 operator*(double sc) const { return AegisVec3(*this) * sc; }\n";
	s += "  AegisVec3 operator/(double sc) const { return AegisVec3(*this) / sc; }\n";
	s += "  double length_squared() const { return AegisVec3(*this).length_squared(); }\n";
	s += "  double length() const { return AegisVec3(*this).length(); }\n";
	s += "  AegisVec3 normalized() const { return AegisVec3(*this).normalized(); }\n";
	s += "  double dot(const AegisVec3 &r) const { return AegisVec3(*this).dot(r); }\n";
	s += "  AegisVec3 cross(const AegisVec3 &r) const { return AegisVec3(*this).cross(r); }\n";
	s += "  double distance_to(const AegisVec3 &r) const { return AegisVec3(*this).distance_to(r); }\n";
	s += "};\n";
	s += "struct AegisRawSlice { void *ptr; int64_t size; };\n";
	s += "template <typename T> struct AegisSlice {\n";
	s += "  T *ptr; int64_t size;\n";
	s += "  static AegisSlice from_raw(void *p, int64_t n) { return {static_cast<T *>(p), n}; }\n";
#ifdef DEBUG_ENABLED
	s += "  T &at(int64_t i) { thread_local T dummy{}; if (i >= 0 && i < size) { return ptr[i]; } dummy = T{}; return dummy; }\n";
#else
	s += "  T &at(int64_t i) { return ptr[i]; }\n";
#endif
	s += "};\n";
	s += "union AegisVal { int64_t i; double f; uint8_t b; AegisVec2 v2; AegisVec3 v3; AegisRawSlice sl; };\n";
	s += "inline int64_t aegis_abs(int64_t v) { return v < 0 ? -v : v; }\n";
	s += "inline double aegis_abs(double v) { return std::fabs(v); }\n";
	s += "template <typename A, typename B> inline auto aegis_min(A a, B b) -> decltype(a < b ? a : b) { return a < b ? a : b; }\n";
	s += "template <typename A, typename B> inline auto aegis_max(A a, B b) -> decltype(a > b ? a : b) { return a > b ? a : b; }\n";
	s += "template <typename V, typename Lo, typename Hi> inline auto aegis_clamp(V v, Lo lo, Hi hi) -> decltype(v < lo ? lo : (v > hi ? hi : v)) { return v < lo ? lo : (v > hi ? hi : v); }\n";
	s += "inline double aegis_lerp(double a, double b, double t) { return a + (b - a) * t; }\n";
	s += "#endif // AEGIS_PRELUDE_INCLUDED\n";
	s += "#ifdef AEGIS_STATIC_LINK\n";
	s += "#define AEGIS_ENTRY_DECL(sym) extern \"C\" void sym(const AegisVal *p_args, AegisVal *r_ret)\n";
	s += "#elif defined(_WIN32)\n";
	s += "#define AEGIS_ENTRY_DECL(sym) extern \"C\" __declspec(dllexport) void aegis_entry(const AegisVal *p_args, AegisVal *r_ret)\n";
	s += "#else\n";
	s += "#define AEGIS_ENTRY_DECL(sym) extern \"C\" __attribute__((visibility(\"default\"))) void aegis_entry(const AegisVal *p_args, AegisVal *r_ret)\n";
	s += "#endif\n";
	return s;
}
struct AsyncJob {
	String hash;
	String dir;
	String cpp_path;
	String lib_path;
	String lib_name;
	String cpp_src;
	String res_src_dir;
	String res_src_path;
	String res_bin_dir;
	String manifest_key;
};

inline std::atomic<int64_t> &active_native_calls() {
	static std::atomic<int64_t> counter{ 0 };
	return counter;
}

inline Mutex &cache_mutex() {
	static Mutex mtx;
	return mtx;
}

inline HashMap<String, CompiledUnit> &mem_cache() {
	static HashMap<String, CompiledUnit> cache;
	return cache;
}

struct PendingBuild {
	Vector<std::shared_ptr<std::atomic<void *>>> targets;
};

inline HashMap<String, PendingBuild> &pending_builds() {
	static HashMap<String, PendingBuild> map;
	return map;
}

inline HashMap<String, void *> &loaded_libs() {
	static HashMap<String, void *> libs;
	return libs;
}

inline Vector<std::weak_ptr<std::atomic<void *>>> &bound_slots() {
	static Vector<std::weak_ptr<std::atomic<void *>>> slots;
	return slots;
}

inline void _register_slot_locked(const std::shared_ptr<std::atomic<void *>> &p_slot) {
	if (!p_slot) {
		return;
	}
	Vector<std::weak_ptr<std::atomic<void *>>> &slots = bound_slots();
	for (int i = slots.size() - 1; i >= 0; i--) {
		std::shared_ptr<std::atomic<void *>> alive = slots[i].lock();
		if (!alive) {
			const int last = slots.size() - 1;
			if (i != last) {
				slots.write[i] = slots[last];
			}
			slots.resize(last);
		} else if (alive.get() == p_slot.get()) {
			return;
		}
	}
	slots.push_back(p_slot);
}

inline void unload_unused_libraries(const HashSet<String> &p_active_hashes = HashSet<String>()) {
	MutexLock lock(cache_mutex());
	Vector<std::weak_ptr<std::atomic<void *>>> &slots = bound_slots();
	for (int i = slots.size() - 1; i >= 0; i--) {
		if (std::shared_ptr<std::atomic<void *>> alive = slots[i].lock()) {
			alive->store(nullptr, std::memory_order_release);
		} else {
			const int last = slots.size() - 1;
			if (i != last) {
				slots.write[i] = slots[last];
			}
			slots.resize(last);
		}
	}
	while (active_native_calls().load(std::memory_order_acquire) > 0) {
		OS::get_singleton()->delay_usec(50);
	}
	Vector<String> to_remove;
	for (const KeyValue<String, void *> &E : loaded_libs()) {
		if (!p_active_hashes.has(E.key)) {
			if (E.value) {
				OS::get_singleton()->close_dynamic_library(E.value);
			}
			mem_cache().erase(E.key);
			to_remove.push_back(E.key);
		}
	}
	for (const String &k : to_remove) {
		loaded_libs().erase(k);
	}
}

struct StaticEntry {
	const char *hash;
	EntryFn fn;
};

inline Vector<StaticEntry> &static_entries() {
	static Vector<StaticEntry> entries;
	return entries;
}

inline void register_static_entry(const char *p_hash, EntryFn p_fn) {
	if (!p_hash || !p_fn) {
		return;
	}
	static_entries().push_back({ p_hash, p_fn });
}

inline EntryFn lookup_static_entry(const String &p_hash) {
	for (const StaticEntry &e : static_entries()) {
		if (p_hash == e.hash) {
			return e.fn;
		}
	}
	return nullptr;
}

inline String _platform_lib_ext(const String &p_plat) {
	if (p_plat.begins_with("windows_")) {
		return ".dll";
	}
	if (p_plat.begins_with("macos_")) {
		return ".dylib";
	}
	return ".so";
}

inline String _resolve_unix_cxx(const String &p_cache_dir) {
	const String env_cxx = OS::get_singleton()->get_environment("CXX").strip_edges();
	if (!env_cxx.is_empty()) {
		return env_cxx;
	}
	const String cache_file = p_cache_dir.path_join("unix_cxx.txt");
	if (FileAccess::exists(cache_file)) {
		const String cached = FileAccess::get_file_as_string(cache_file).strip_edges();
		if (!cached.is_empty()) {
			return cached;
		}
	}
	const char *candidates[] = { "c++", "clang++", "g++" };
	for (const char *cand : candidates) {
		List<String> ver_args;
		ver_args.push_back("--version");
		String out;
		int code = -1;
		if (OS::get_singleton()->execute(cand, ver_args, &out, &code, true) == OK && code == 0) {
			Ref<FileAccess> cf = FileAccess::open(cache_file, FileAccess::WRITE);
			if (cf.is_valid()) {
				cf->store_string(cand);
			}
			return String(cand);
		}
	}
	return String("c++");
}

inline String _find_android_ndk_clang(const String &p_target_plat) {
	String triple;
	if (p_target_plat == "android_arm64") {
		triple = "aarch64-linux-android21-clang++";
	} else if (p_target_plat == "android_x86_64") {
		triple = "x86_64-linux-android21-clang++";
	} else if (p_target_plat == "android_arm32") {
		triple = "armv7a-linux-androideabi21-clang++";
	} else {
		return String();
	}
	Vector<String> ndk_roots;
	const String env_ndk = OS::get_singleton()->get_environment("ANDROID_NDK_ROOT").strip_edges();
	if (!env_ndk.is_empty()) {
		ndk_roots.push_back(env_ndk);
	}
	const String env_ndk_home = OS::get_singleton()->get_environment("ANDROID_NDK_HOME").strip_edges();
	if (!env_ndk_home.is_empty()) {
		ndk_roots.push_back(env_ndk_home);
	}
	const String env_sdk = OS::get_singleton()->get_environment("ANDROID_HOME").strip_edges();
	if (!env_sdk.is_empty()) {
		const String ndk_parent = env_sdk.path_join("ndk");
		if (DirAccess::exists(ndk_parent)) {
			Ref<DirAccess> da = DirAccess::open(ndk_parent);
			if (da.is_valid()) {
				da->list_dir_begin();
				String sub = da->get_next();
				while (!sub.is_empty()) {
					if (da->current_is_dir() && !sub.begins_with(".")) {
						ndk_roots.push_back(ndk_parent.path_join(sub));
					}
					sub = da->get_next();
				}
				da->list_dir_end();
			}
		}
	}
#ifdef WINDOWS_ENABLED
	const String suffix = ".cmd";
#else
	const String suffix = "";
#endif
	for (const String &root : ndk_roots) {
		const String prebuilt_dir = root.path_join("toolchains/llvm/prebuilt");
		Ref<DirAccess> pda = DirAccess::open(prebuilt_dir);
		if (pda.is_null()) {
			continue;
		}
		pda->list_dir_begin();
		String host_tag = pda->get_next();
		while (!host_tag.is_empty()) {
			if (pda->current_is_dir() && !host_tag.begins_with(".")) {
				const String bin = prebuilt_dir.path_join(host_tag).path_join("bin").path_join(triple + suffix);
				if (FileAccess::exists(bin)) {
					pda->list_dir_end();
					return bin;
				}
			}
			host_tag = pda->get_next();
		}
		pda->list_dir_end();
	}
	return String();
}

inline bool generate_static_registry(const String &p_src_dir, const String &p_out_cpp_path) {
	if (!DirAccess::exists(p_src_dir)) {
		return false;
	}
	Ref<DirAccess> da = DirAccess::open(p_src_dir);
	if (da.is_null()) {
		return false;
	}
	Vector<String> hashes;
	da->list_dir_begin();
	String fname = da->get_next();
	while (!fname.is_empty()) {
		if (!da->current_is_dir() && fname.ends_with(".cpp") && !fname.begins_with("aegis_static_registry")) {
			const String base = fname.get_basename();
			if (base.is_valid_ascii_identifier() || (!base.is_empty() && ("u_" + base).is_valid_ascii_identifier())) {
				hashes.push_back(base);
			}
		}
		fname = da->get_next();
	}
	da->list_dir_end();
	if (hashes.is_empty()) {
		return false;
	}
	hashes.sort();
	StringBuilder reg;
	reg += "#include <cmath>\n#include <cstdint>\n";
	reg += "#define AEGIS_STATIC_LINK 1\n";
	for (const String &h : hashes) {
		reg += "namespace aegis_unit_" + h + " {\n";
		reg += "#undef AEGIS_PRELUDE_INCLUDED\n";
		reg += "#define AEGIS_UNIT_HASH aegis_entry_" + h + "\n";
		reg += "#include \"" + h + ".cpp\"\n";
		reg += "#undef AEGIS_UNIT_HASH\n";
		reg += "} // namespace aegis_unit_" + h + "\n";
	}
	reg += "namespace AegisNativeJIT {\n";
	reg += "using EntryFn = void (*)(const union Value *p_args, union Value *r_ret);\n";
	reg += "void register_static_entry(const char *p_hash, EntryFn p_fn);\n";
	reg += "static struct AegisStaticAutoReg {\n";
	reg += "  AegisStaticAutoReg() {\n";
	for (const String &h : hashes) {
		reg += "    register_static_entry(\"" + h + "\", reinterpret_cast<EntryFn>(&aegis_unit_" + h + "::aegis_entry_" + h + "));\n";
	}
	reg += "  }\n";
	reg += "} _aegis_static_auto_reg;\n";
	reg += "} // namespace AegisNativeJIT\n";
	Ref<FileAccess> out = FileAccess::open(p_out_cpp_path, FileAccess::WRITE);
	if (out.is_null()) {
		return false;
	}
	out->store_string(reg.as_string());
	out->flush();
	return true;
}

inline bool cross_compile_source(const String &p_cpp_path, const String &p_out_lib_path, const String &p_target_plat, String *r_err = nullptr) {
	if (p_target_plat.begins_with("android_")) {
		const String ndk_clang = _find_android_ndk_clang(p_target_plat);
		if (ndk_clang.is_empty()) {
			return false;
		}
		List<String> ndk_args;
		ndk_args.push_back("-O3");
		ndk_args.push_back("-shared");
		ndk_args.push_back("-fPIC");
		ndk_args.push_back("-fvisibility=hidden");
		ndk_args.push_back("-std=c++17");
#ifdef REAL_T_IS_DOUBLE
		ndk_args.push_back("-DAEGIS_REAL_T_IS_DOUBLE");
#endif
		ndk_args.push_back(p_cpp_path);
		ndk_args.push_back("-o");
		ndk_args.push_back(p_out_lib_path);
		String ndk_log;
		int ndk_code = -1;
		if (OS::get_singleton()->execute(ndk_clang, ndk_args, &ndk_log, &ndk_code, true) != OK || ndk_code != 0) {
			if (r_err) {
				*r_err = ndk_log.strip_edges();
			}
			return false;
		}
		return FileAccess::exists(p_out_lib_path);
	}
	String zig_target;
	if (p_target_plat == "linux_x86_64") {
		zig_target = "x86_64-linux-gnu";
	} else if (p_target_plat == "linux_arm64") {
		zig_target = "aarch64-linux-gnu";
	} else if (p_target_plat == "windows_x86_64") {
		zig_target = "x86_64-windows-gnu";
	} else if (p_target_plat == "macos_arm64") {
		zig_target = "aarch64-macos";
	} else if (p_target_plat == "macos_x86_64") {
		zig_target = "x86_64-macos";
	} else {
		return false;
	}
	List<String> args;
	args.push_back("c++");
	args.push_back("-target");
	args.push_back(zig_target);
	args.push_back("-O3");
	args.push_back("-shared");
	args.push_back("-fPIC");
	args.push_back("-fvisibility=hidden");
	args.push_back("-std=c++17");
#ifdef REAL_T_IS_DOUBLE
	args.push_back("-DAEGIS_REAL_T_IS_DOUBLE");
#endif
	args.push_back(p_cpp_path);
	args.push_back("-o");
	args.push_back(p_out_lib_path);
	String build_log;
	int exit_code = -1;
	if (OS::get_singleton()->execute("zig", args, &build_log, &exit_code, true) != OK || exit_code != 0) {
		if (r_err) {
			*r_err = build_log.strip_edges();
		}
		return false;
	}
	return FileAccess::exists(p_out_lib_path);
}

inline bool _build_and_load(const AsyncJob &p_job, CompiledUnit &r_unit, String *r_err = nullptr) {
#ifdef TOOLS_ENABLED
	if (!p_job.res_src_dir.is_empty() && !p_job.res_src_path.is_empty()) {
		DirAccess::make_dir_recursive_absolute(p_job.res_src_dir);
		if (!FileAccess::exists(p_job.res_src_path)) {
			Ref<FileAccess> sf = FileAccess::open(p_job.res_src_path, FileAccess::WRITE);
			if (sf.is_valid()) {
				sf->store_string(p_job.cpp_src);
				sf->flush();
			}
		}
	}
	if (!FileAccess::exists(p_job.lib_path)) {
		{
			Ref<FileAccess> f = FileAccess::open(p_job.cpp_path, FileAccess::WRITE);
			if (f.is_null()) {
				if (r_err) {
					*r_err = TTR("Failed to write generated C++ source.");
				}
				return false;
			}
			f->store_string(p_job.cpp_src);
		}

		List<String> args;
		int exit_code = -1;
		String build_log;
#ifdef WINDOWS_ENABLED
		const String cmd_path = p_job.dir.path_join("build_" + p_job.hash + ".cmd");
		String cmd_src;
		if (!p_job.hash.is_valid_hex_number(false)) {
			if (r_err) {
				*r_err = TTR("Invalid native unit hash.");
			}
			return false;
		}
		const String safe_dir = p_job.dir.replace("/", "\\").replace("%", "%%");
		cmd_src += "@echo off\r\n";
		cmd_src += "setlocal DisableDelayedExpansion\r\n";
		cmd_src += "chcp 65001 >nul\r\n";
		cmd_src += "cd /d \"" + safe_dir + "\"\r\n";
		cmd_src += "where cl.exe >nul 2>nul\r\n";
		cmd_src += "if not errorlevel 1 goto :run_cl\r\n";
		cmd_src += "set \"VS_DIR=\"\r\n";
		cmd_src += "if exist \"vs_path.txt\" set /p VS_DIR=<\"vs_path.txt\"\r\n";
		cmd_src += "if defined VS_DIR if exist \"%VS_DIR%\\VC\\Auxiliary\\Build\\vcvars64.bat\" goto :call_vs\r\n";
		cmd_src += "set \"VSWHERE=%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe\"\r\n";
		cmd_src += "if not exist \"%VSWHERE%\" goto :run_cl\r\n";
		cmd_src += "\"%VSWHERE%\" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > \"vs_path.txt\"\r\n";
		cmd_src += "set /p VS_DIR=<\"vs_path.txt\"\r\n";
		cmd_src += ":call_vs\r\n";
		cmd_src += "if exist \"%VS_DIR%\\VC\\Auxiliary\\Build\\vcvars64.bat\" call \"%VS_DIR%\\VC\\Auxiliary\\Build\\vcvars64.bat\" >nul\r\n";
		cmd_src += ":run_cl\r\n";
		cmd_src += "set \"VSLANG=1033\"\r\n";
		cmd_src += "cl.exe /nologo /O2 /LD /std:c++17 "
#ifdef REAL_T_IS_DOUBLE
				"/DAEGIS_REAL_T_IS_DOUBLE "
#endif
				"\"" + p_job.hash + ".cpp\" /Fe:\"" + p_job.hash + ".dll\" /Fo:\"" + p_job.hash + ".obj\"\r\n";
		{
			Ref<FileAccess> cf = FileAccess::open(cmd_path, FileAccess::WRITE);
			if (cf.is_null()) {
				return false;
			}
			cf->store_string(cmd_src);
		}
		args.push_back("/c");
		args.push_back(cmd_path.replace("/", "\\"));
		if (OS::get_singleton()->execute("cmd.exe", args, &build_log, &exit_code, true) != OK || exit_code != 0) {
			if (r_err) {
				*r_err = vformat(TTR("C++ build failed (exit %d): %s"), exit_code, build_log.strip_edges());
			}
			return false;
		}
#else
		const String cxx = _resolve_unix_cxx(p_job.dir);
		args.push_back("-O3");
		args.push_back("-shared");
		args.push_back("-fPIC");
		args.push_back("-fvisibility=hidden");
		args.push_back("-std=c++17");
#ifdef MACOS_ENABLED
		const String arch = Engine::get_singleton()->get_architecture_name().to_lower();
		if (arch == "arm64" || arch == "x86_64") {
			args.push_back("-arch");
			args.push_back(arch);
		}
#endif
#ifdef REAL_T_IS_DOUBLE
		args.push_back("-DAEGIS_REAL_T_IS_DOUBLE");
#endif
		args.push_back(p_job.cpp_path);
		args.push_back("-o");
		args.push_back(p_job.lib_path);
		if (OS::get_singleton()->execute(cxx, args, &build_log, &exit_code, true) != OK || exit_code != 0) {
			if (r_err) {
				*r_err = vformat(TTR("C++ build failed (exit %d): %s"), exit_code, build_log.strip_edges());
			}
			return false;
		}
#endif
	}

	if (FileAccess::exists(p_job.lib_path)) {
		DirAccess::make_dir_recursive_absolute(p_job.res_bin_dir);
		const String abs_res_lib = p_job.res_bin_dir.path_join(p_job.lib_name);
		if (!FileAccess::exists(abs_res_lib)) {
			PackedByteArray built_bytes = FileAccess::get_file_as_bytes(p_job.lib_path);
			if (!built_bytes.is_empty()) {
				Ref<FileAccess> res_out = FileAccess::open(abs_res_lib, FileAccess::WRITE);
				if (res_out.is_valid()) {
					res_out->store_buffer(built_bytes);
					res_out->flush();
				}
			}
		}

		MutexLock lock(cache_mutex());
		const String manifest_path = p_job.res_bin_dir.path_join(".manifest");
		HashMap<String, String> manifest;
		if (FileAccess::exists(manifest_path)) {
			Ref<FileAccess> mf = FileAccess::open(manifest_path, FileAccess::READ);
			while (mf.is_valid() && !mf->eof_reached()) {
				const String line = mf->get_line().strip_edges();
				const int eq = line.find_char('=');
				if (eq > 0) {
					manifest.insert(line.substr(0, eq), line.substr(eq + 1));
				}
			}
		}
		if (!p_job.manifest_key.is_empty()) {
			if (const String *prev_file = manifest.getptr(p_job.manifest_key)) {
				if (*prev_file != p_job.lib_name) {
					const String old_path = p_job.res_bin_dir.path_join(*prev_file);
					if (FileAccess::exists(old_path)) {
						DirAccess::remove_absolute(old_path);
					}
				}
			}
			manifest.insert(p_job.manifest_key, p_job.lib_name);
			Ref<FileAccess> mf_out = FileAccess::open(manifest_path, FileAccess::WRITE);
			if (mf_out.is_valid()) {
				for (const KeyValue<String, String> &E : manifest) {
					mf_out->store_line(E.key + "=" + E.value);
				}
				mf_out->flush();
			}
		}
	}
#endif

	void *lib = nullptr;
	{
		MutexLock lock(cache_mutex());
		if (void *const *existing = loaded_libs().getptr(p_job.hash)) {
			lib = *existing;
		}
	}
	if (!lib) {
		if (OS::get_singleton()->open_dynamic_library(p_job.lib_path, lib) != OK || !lib) {
			return false;
		}
	}
	void *sym = nullptr;
	if (OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "aegis_entry", sym) != OK || !sym) {
		MutexLock lock(cache_mutex());
		if (!loaded_libs().has(p_job.hash)) {
			OS::get_singleton()->close_dynamic_library(lib);
		}
		return false;
	}

	r_unit.lib_handle = lib;
	r_unit.fn = reinterpret_cast<EntryFn>(sym);
	MutexLock lock(cache_mutex());
	loaded_libs().insert(p_job.hash, lib);
	mem_cache().insert(p_job.hash, r_unit);
	return true;
}
inline void _run_async_job(void *p_userdata) {
	AsyncJob *job = static_cast<AsyncJob *>(p_userdata);
	CompiledUnit unit;
	String err;
	const bool ok = _build_and_load(*job, unit, &err);

	Vector<std::shared_ptr<std::atomic<void *>>> targets;
	{
		MutexLock lock(cache_mutex());
		if (PendingBuild *pb = pending_builds().getptr(job->hash)) {
			targets = pb->targets;
			pending_builds().erase(job->hash);
		}
	}

	if (ok) {
		for (const std::shared_ptr<std::atomic<void *>> &slot : targets) {
			if (slot) {
				slot->store(reinterpret_cast<void *>(unit.fn), std::memory_order_release);
			}
		}
	} else if (!err.is_empty()) {
		WARN_PRINT(vformat(TTR("@native fallback to GDScriptVM in '%s': %s"), job->manifest_key, err));
	}
	memdelete(job);
}

inline bool compile_function(const GDScriptParser::FunctionNode *p_func, const GDScriptParser::ClassNode *p_owner_class, const String &p_script_path, const std::shared_ptr<std::atomic<void *>> &p_target_slot, CompiledUnit &r_unit, String *r_reason = nullptr) {
	auto fail = [&](const String &p_msg) -> bool {
		if (r_reason) {
			*r_reason = p_msg;
		}
		return false;
	};

	String sig_err;
	if (!_validate_signature(p_func, sig_err)) {
		return fail(sig_err);
	}

	HashSet<StringName> peer_names;
	Vector<const GDScriptParser::FunctionNode *> peers;
	if (p_owner_class) {
		for (const GDScriptParser::ClassNode::Member &m : p_owner_class->members) {
			if (m.type == GDScriptParser::ClassNode::Member::FUNCTION && m.function && m.function->is_native) {
				String dummy;
				if (_validate_signature(m.function, dummy)) {
					peer_names.insert(m.function->identifier->name);
					peers.push_back(m.function);
				}
			}
		}
	}
	if (!peer_names.has(p_func->identifier->name)) {
		peer_names.insert(p_func->identifier->name);
		peers.push_back(p_func);
	}

	Emitter em;
	em.peer_native_fns = &peer_names;
	em.out += _cpp_prelude();

	auto make_sig = [](const GDScriptParser::FunctionNode *p_fn) -> String {
		String sig = "static " + _cpp_type(p_fn->return_type_constraint.builtin_type) + " fn_" + String(p_fn->identifier->name) + "(";
		for (uint32_t i = 0; i < p_fn->parameters.size(); i++) {
			if (i > 0) {
				sig += ", ";
			}
			const auto *prm = p_fn->parameters[i];
			sig += _cpp_type(_resolve_param_type(prm).builtin_type) + " v_" + String(prm->identifier->name);
		}
		return sig + ")";
	};

	for (const GDScriptParser::FunctionNode *pf : peers) {
		em.out += make_sig(pf) + ";\n";
	}

	for (const GDScriptParser::FunctionNode *pf : peers) {
		const Variant::Type rt = pf->return_type_constraint.builtin_type;
		Emitter fn_em;
		fn_em.peer_native_fns = &peer_names;
		if (!fn_em.emit_suite(pf->body, rt)) {
			if (pf == p_func) {
				const String detail = fn_em.failed_detail.is_empty() ? String("unsupported construct") : fn_em.failed_detail;
				return fail(vformat("%s: %s (line %d)", TTR("Function body contains an unsupported statement, expression, or type."), detail, fn_em.failed_line));
			}
			em.out += make_sig(pf) + ((rt == Variant::NIL) ? " {}\n" : " { return {}; }\n");
			continue;
		}
		em.out += make_sig(pf) + " {\n" + fn_em.out.as_string() + "}\n";
	}

	const Variant::Type ret_t = p_func->return_type_constraint.builtin_type;
	em.out += "#ifndef AEGIS_UNIT_HASH\n#define AEGIS_UNIT_HASH aegis_entry\n#endif\nAEGIS_ENTRY_DECL(AEGIS_UNIT_HASH) {\n";
	String call_args;
	for (uint32_t i = 0; i < p_func->parameters.size(); i++) {
		if (i > 0) {
			call_args += ", ";
		}
		const Variant::Type pt = _resolve_param_type(p_func->parameters[i]).builtin_type;
		const String slot = "p_args[" + itos(i) + "]";
		call_args += _is_packed_array(pt) ? _slice_unpack_expr(pt, slot) : (slot + "." + _union_field(pt));
	}
	if (ret_t == Variant::NIL) {
		em.out += "fn_" + String(p_func->identifier->name) + "(" + call_args + ");\n";
	} else {
		em.out += "r_ret->" + _union_field(ret_t) + " = fn_" + String(p_func->identifier->name) + "(" + call_args + ");\n";
	}
	em.out += "}\n";

	const String cpp_src = em.out.as_string();
	const String plat = _platform_tag();
#ifdef REAL_T_IS_DOUBLE
	const String real_tag = "f64";
#else
	const String real_tag = "f32";
#endif
	const String hash = String::num_uint64((String(ABI_VERSION) + ":" + real_tag + ":" + plat + ":" + cpp_src).hash64(), 16);

	{
		MutexLock lock(cache_mutex());
		_register_slot_locked(p_target_slot);
		if (const CompiledUnit *cached = mem_cache().getptr(hash)) {
			r_unit = *cached;
			return true;
		}
	}

	if (EntryFn static_fn = lookup_static_entry(hash)) {
		r_unit.fn = static_fn;
		MutexLock lock(cache_mutex());
		mem_cache().insert(hash, r_unit);
		return true;
	}

#ifdef TOOLS_ENABLED
	const String dir = ProjectSettings::get_singleton()->globalize_path("res://.godot/aegis_native").path_join(plat);
#else
	const String dir = ProjectSettings::get_singleton()->globalize_path("user://aegis_native").path_join(plat);
#endif
	DirAccess::make_dir_recursive_absolute(dir);

#ifdef WINDOWS_ENABLED
	const String ext = ".dll";
#elif defined(MACOS_ENABLED)
	const String ext = ".dylib";
#else
	const String ext = ".so";
#endif
#ifdef ANDROID_ENABLED
	const String lib_name = "lib" + hash + ext;
#else
	const String lib_name = hash + ext;
#endif
	const String lib_path = dir.path_join(lib_name);
	const String res_src_dir = ProjectSettings::get_singleton()->globalize_path("res://aegis_native/src");
	const String res_src_path = res_src_dir.path_join(hash + ".cpp");
	const String exe_lib_path = OS::get_singleton()->get_executable_path().get_base_dir().path_join("aegis_native").path_join("bin").path_join(plat).path_join(lib_name);
	const String exe_flat_lib_path = OS::get_singleton()->get_executable_path().get_base_dir().path_join(lib_name);
	const String res_bin_rel = "res://aegis_native/bin/" + plat;
	const String res_bin_dir = ProjectSettings::get_singleton()->globalize_path(res_bin_rel);
	const String res_lib_path = res_bin_rel + "/" + lib_name;

	String ready_path;
	if (FileAccess::exists(exe_lib_path)) {
		ready_path = exe_lib_path;
	} else if (FileAccess::exists(exe_flat_lib_path)) {
		ready_path = exe_flat_lib_path;
	} else if (FileAccess::exists(lib_path)) {
		ready_path = lib_path;
	} else if (FileAccess::exists(res_lib_path)) {
		PackedByteArray bytes = FileAccess::get_file_as_bytes(res_lib_path);
		if (!bytes.is_empty()) {
			Ref<FileAccess> out_lib = FileAccess::open(lib_path, FileAccess::WRITE);
			if (out_lib.is_valid()) {
				out_lib->store_buffer(bytes);
				out_lib->flush();
				ready_path = lib_path;
			}
		}
	}

	if (!ready_path.is_empty()) {
		void *lib = nullptr;
		{
			MutexLock lock(cache_mutex());
			if (void *const *existing = loaded_libs().getptr(hash)) {
				lib = *existing;
			}
		}
		if (!lib) {
			OS::get_singleton()->open_dynamic_library(ready_path, lib);
		}
		if (lib) {
			void *sym = nullptr;
			if (OS::get_singleton()->get_dynamic_library_symbol_handle(lib, "aegis_entry", sym) == OK && sym) {
				r_unit.lib_handle = lib;
				r_unit.fn = reinterpret_cast<EntryFn>(sym);
				MutexLock lock(cache_mutex());
				loaded_libs().insert(hash, lib);
				mem_cache().insert(hash, r_unit);
				return true;
			}
			MutexLock lock(cache_mutex());
			if (!loaded_libs().has(hash)) {
				OS::get_singleton()->close_dynamic_library(lib);
			}
		}
	}

#ifdef TOOLS_ENABLED
	{
		MutexLock lock(cache_mutex());
		if (const CompiledUnit *cached = mem_cache().getptr(hash)) {
			r_unit = *cached;
			return true;
		}
		if (PendingBuild *pb = pending_builds().getptr(hash)) {
			if (p_target_slot) {
				pb->targets.push_back(p_target_slot);
			}
			return true;
		}
		PendingBuild pb;
		if (p_target_slot) {
			pb.targets.push_back(p_target_slot);
		}
		pending_builds().insert(hash, pb);
	}

	AsyncJob *job = memnew(AsyncJob);
	job->hash = hash;
	job->dir = dir;
	job->cpp_path = dir.path_join(hash + ".cpp");
	job->lib_path = lib_path;
	job->lib_name = lib_name;
	job->cpp_src = cpp_src;
	job->res_src_dir = res_src_dir;
	job->res_src_path = res_src_path;
	job->res_bin_dir = res_bin_dir;
	job->manifest_key = p_script_path + "::" + String(p_func->identifier->name);
	WorkerThreadPool::get_singleton()->add_native_task(&_run_async_job, job, false, "AegisNativeCompile");
#endif
	return true;
}

} // namespace AegisNativeJIT
