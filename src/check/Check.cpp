#include "cluau/check.h"

#include "Luau/Ast.h"
#include "Luau/Module.h"
#include "Luau/Type.h"
#include "Luau/TypePack.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <tuple>

namespace cluau::check {

	namespace {

		bool IsAny(Luau::TypeId type)
		{
			return Luau::get<Luau::AnyType>(Luau::follow(type)) != nullptr;
		}

		// Unannotated and not pinned down by context: an inferred any or a
		// fresh generic.
		bool IsLoose(Luau::TypeId type)
		{
			type = Luau::follow(type);
			return Luau::get<Luau::AnyType>(type) || Luau::get<Luau::GenericType>(type) || Luau::get<Luau::FreeType>(type);
		}

		std::string NameOf(const Luau::AstName& name) { return name.value ? name.value : ""; }

		// `T?`'s T (the type itself otherwise).
		Luau::TypeId WithoutNil(Luau::TypeId type)
		{
			type = Luau::follow(type);
			if (const Luau::UnionType* u = Luau::get<Luau::UnionType>(type))
			{
				std::optional<Luau::TypeId> only;
				for (Luau::TypeId part : u->options)
				{
					part = Luau::follow(part);
					if (Luau::isNil(part))
						continue;
					if (only)
						return type;
					only = part;
				}
				if (only)
					return *only;
			}
			return type;
		}

		bool IsNameChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

		// A type's text names `any` (not a member's `M.any`, a key's `any:`
		// or a string's): a field's type, or a signal's parameter list.
		bool NamesAny(const std::string& text)
		{
			char quote = 0;
			for (size_t i = 0; i < text.size(); i++)
			{
				const char c = text[i];
				if (quote)
				{
					if (c == '\\')
						i++;
					else if (c == quote)
						quote = 0;
					continue;
				}
				if (c == '"' || c == '\'' || c == '`')
				{
					quote = c;
					continue;
				}
				if (text.compare(i, 3, "any") != 0 || (i > 0 && (IsNameChar(text[i - 1]) || text[i - 1] == '.')) ||
					(i + 3 < text.size() && IsNameChar(text[i + 3])))
					continue;
				size_t after = i + 3;
				while (after < text.size() && (text[after] == ' ' || text[after] == '\t'))
					after++;
				// `any: T`: a table type's key, or (in a parameter list) a parameter's name.
				if (after < text.size() && text[after] == ':')
					continue;
				return true;
			}
			return false;
		}

		// A function body's own `return <value>` (nested functions excluded).
		struct ReturnFinder : Luau::AstVisitor
		{
			bool Found = false;
			bool visit(Luau::AstExprFunction*) override { return false; }
			bool visit(Luau::AstStatReturn* ret) override
			{
				if (ret->list.size > 0)
					Found = true;
				return false;
			}
		};

		class Rules : public Luau::AstVisitor
		{
		public:
			Rules(const Luau::Module& module, const TranslateResult& translation)
				: m_Module(module), m_Translation(translation)
			{
				for (const Exemption& e : translation.Exemptions)
					m_Exempt[e.Line] = false;
				// The const locals, by their Luau position.
				for (const Range& r : translation.ConstNames)
				{
					const Position luau = translation.Map.ToLuau(r.Begin);
					m_ConstPositions.insert({ luau.Line, luau.Col });
				}
			}

			std::vector<Finding> Findings;

			// A class's field types and signal parameters are written on the
			// class's generated line (its type), which the rules skip: an any
			// in one is reported at the field or signal.
			void NoteClassMembers()
			{
				for (const ClassInfo& c : m_Translation.Classes)
				{
					for (const ClassField& f : c.Fields)
						if (NamesAny(f.Type))
							NoteAnyAt(f.At, "an explicit any", false);
					for (const ClassSignal& signal : c.Signals)
						if (NamesAny(signal.Params))
							NoteAnyAt(signal.At, "an explicit any", false);
				}
			}

			void Finish()
			{
				// Any-typed values the script uses, one finding per line: the
				// first on it, and of those starting there the shortest (`m`
				// of `m.f(x)`), whatever order the map holds them in.
				std::vector<Luau::Location> anys;
				for (const auto& [expr, type] : m_Module.astTypes)
					if (expr && IsAny(type))
						anys.push_back(expr->location);
				std::sort(anys.begin(), anys.end(), [](const Luau::Location& a, const Luau::Location& b) {
					return a.begin != b.begin ? a.begin < b.begin : a.end < b.end;
				});
				for (const Luau::Location& location : anys)
					NoteAny(location, "a value of type any", true);
				for (const auto& [line, used] : m_Exempt)
					if (!used)
					{
						Finding f;
						f.At = { { line, 0 }, { line, 0 } };
						f.Code = "UnusedExemption";
						f.Message = "this allow-any exemption covers nothing - remove it";
						f.Warning = true;
						Findings.push_back(std::move(f));
					}
				std::stable_sort(Findings.begin(), Findings.end(), [](const Finding& a, const Finding& b) { return a.At.Begin < b.At.Begin; });
			}

			bool visit(Luau::AstType*) override { return true; }
			// Return types and variadic types: `(): any`, `(...any) -> ()`.
			bool visit(Luau::AstTypePack*) override { return true; }

			bool visit(Luau::AstTypeReference* type) override
			{
				if (!type->prefix && NameOf(type->name) == "any")
					NoteAny(type->location, "an explicit any");
				return true;
			}

			void NoteLocal(Luau::AstLocal* local)
			{
				if (m_ConstPositions.count({ (int)local->location.begin.line, (int)local->location.begin.column }))
					m_Consts.insert(local);
			}

			// A loop's variables (`for (const i = 1, n)`).
			bool visit(Luau::AstStatFor* stat) override
			{
				NoteLocal(stat->var);
				return true;
			}

			bool visit(Luau::AstStatForIn* stat) override
			{
				for (Luau::AstLocal* local : stat->vars)
					NoteLocal(local);
				return true;
			}

			bool visit(Luau::AstStatLocal* stat) override
			{
				for (Luau::AstLocal* local : stat->vars)
					NoteLocal(local);
				// `const f = function(...) { ... }` is a declared function.
				for (size_t i = 0; i < stat->values.size && i < stat->vars.size; i++)
					if (Luau::AstExprFunction* fn = stat->values.data[i]->as<Luau::AstExprFunction>())
					{
						m_Declared.insert(fn);
						// `const f = function(x) { ... }` is declared: no context
						// gives its parameters their types (a typed local's does).
						if (!stat->vars.data[i]->annotation)
							m_Untyped.insert(fn);
						CheckReturn(fn, stat->vars.data[i]->location);
					}
				return true;
			}

			bool visit(Luau::AstStatAssign* stat) override
			{
				for (Luau::AstExpr* target : stat->vars)
					CheckConstTarget(target);
				// `g = function(...) { ... }`, `T.Make = function(...) { ... }`
				// (a class's `static Make = function`): a function assigned
				// to a local or a member annotates its return type, unless
				// what it is assigned to has a declared type.
				for (size_t i = 0; i < stat->values.size && i < stat->vars.size; i++)
					if (Luau::AstExprFunction* fn = stat->values.data[i]->as<Luau::AstExprFunction>())
					{
						Luau::AstExpr* target = stat->vars.data[i];
						if (FieldDefault(target))
							continue;
						Luau::Location name = target->location;
						bool declaredType = false;
						if (Luau::AstExprLocal* local = target->as<Luau::AstExprLocal>())
							declaredType = local->local->annotation != nullptr;
						else
						{
							if (Luau::AstExprIndexName* index = target->as<Luau::AstExprIndexName>())
								name = index->indexLocation;
							const Luau::TypeId* expected = m_Module.astExpectedTypes.find(fn);
							const Luau::TypeId* own = m_Module.astTypes.find(fn);
							declaredType = expected && !IsLoose(*expected) && !(own && Luau::follow(*expected) == Luau::follow(*own));
						}
						if (declaredType)
							continue;
						m_Declared.insert(fn);
						CheckReturn(fn, name);
					}
				return true;
			}

			bool visit(Luau::AstStatCompoundAssign* stat) override
			{
				CheckConstTarget(stat->var);
				return true;
			}

			bool visit(Luau::AstExprFunction* fn) override
			{
				const Luau::TypeId* fnType = m_Module.astTypes.find(fn);
				const Luau::FunctionType* ftv = fnType ? Luau::get<Luau::FunctionType>(Luau::follow(*fnType)) : nullptr;
				std::vector<Luau::TypeId> params;
				if (ftv)
					params = Luau::flatten(ftv->argTypes).first;
				// The type its context gives it: the parameter it is passed to,
				// or what it is assigned to when that has a declared type. Not
				// a declared function's, nor one Luau took from the function
				// itself (a member a table gets by the assignment), nor one
				// inferred from what the body does with a parameter.
				const Luau::TypeId* expected = m_Module.astExpectedTypes.find(fn);
				const bool fromContext = expected && !IsLoose(*expected) && !m_Untyped.count(fn) &&
					!(fnType && Luau::follow(*expected) == Luau::follow(*fnType));
				const Luau::FunctionType* given = fromContext ? Luau::get<Luau::FunctionType>(WithoutNil(*expected)) : nullptr;
				std::vector<Luau::TypeId> givenParams;
				std::optional<Luau::TypePackId> givenRest;
				if (given)
					std::tie(givenParams, givenRest) = Luau::flatten(given->argTypes);
				const size_t offset = fn->self ? 1 : 0; // a method's implicit self
				for (size_t i = 0; i < fn->args.size; i++)
				{
					Luau::AstLocal* arg = fn->args.data[i];
					// `%error-id%`: what Luau's parser names a parameter it could not read.
					if (arg->annotation || NameOf(arg->name) == "self" || NameOf(arg->name).rfind('%', 0) == 0)
						continue;
					const size_t at = i + offset;
					bool typed = false;
					if (given && at < givenParams.size())
						typed = !IsLoose(givenParams[at]);
					else if (given && givenRest)
					{
						const Luau::VariadicTypePack* rest = Luau::get<Luau::VariadicTypePack>(Luau::follow(*givenRest));
						typed = rest && !IsLoose(rest->ty);
					}
					else if (fromContext && !given)
						typed = at < params.size() && !IsLoose(params[at]); // a union of functions, overloads: as Luau read them
					if (typed)
						continue; // its type came from context
					Note(arg->location, "AnnotateParameter", "annotate the parameter '" + NameOf(arg->name) + "' (strict typing)");
				}
				if (fn->vararg && !fn->varargAnnotation)
					Note(fn->varargLocation, "AnnotateParameter", "annotate the variadic parameter: ...: Type (strict typing)");
				// A function expression whose type no context gives (a
				// callback's comes from the parameter it is passed to): its
				// return type is annotated, as a declared function's is.
				if (!m_Declared.count(fn))
				{
					const Luau::TypeId* expected = m_Module.astExpectedTypes.find(fn);
					if (!expected || IsLoose(*expected))
					{
						const Luau::Position begin = fn->location.begin;
						CheckReturn(fn, Luau::Location(begin, Luau::Position(begin.line, begin.column + 8))); // `function`
					}
				}
				return true;
			}

			bool visit(Luau::AstStatFunction* stat) override
			{
				m_Declared.insert(stat->func);
				m_Untyped.insert(stat->func);
				CheckReturn(stat->func, stat->name->location);
				return true;
			}

			bool visit(Luau::AstStatLocalFunction* stat) override
			{
				NoteLocal(stat->name); // `const function f()`
				m_Declared.insert(stat->func);
				m_Untyped.insert(stat->func);
				CheckReturn(stat->func, stat->name->location);
				return true;
			}

		private:
			// `Class.Fields.name = function() return <default> end`: the
			// function the translation wraps a field's default in.
			bool FieldDefault(Luau::AstExpr* target) const
			{
				Luau::AstExprIndexName* field = target->as<Luau::AstExprIndexName>();
				Luau::AstExprIndexName* fields = field ? field->expr->as<Luau::AstExprIndexName>() : nullptr;
				if (!fields || NameOf(fields->index) != "Fields")
					return false;
				const int line = (int)target->location.begin.line;
				for (const ClassInfo& c : m_Translation.Classes)
					for (const ClassField& f : c.Fields)
						if (f.At.Begin.Line == line && f.Name == NameOf(field->index))
							return true;
				return false;
			}

			bool Generated(const Luau::Location& location) const
			{
				for (const Range& g : m_Translation.Generated)
					if ((int)location.begin.line == g.Begin.Line && (int)location.begin.column >= g.Begin.Col && (int)location.begin.column < g.End.Col)
						return true;
				return false;
			}

			Range ToSource(const Luau::Location& location) const
			{
				const Position begin = m_Translation.Map.FromLuau({ (int)location.begin.line, (int)location.begin.column });
				const Position end = m_Translation.Map.FromLuau({ (int)location.end.line, (int)location.end.column });
				return { begin, end };
			}

			void Note(const Luau::Location& location, const char* code, std::string message, bool warning = false)
			{
				if (Generated(location))
					return;
				Finding f;
				f.At = ToSource(location);
				f.Code = code;
				f.Message = std::move(message);
				f.Warning = warning;
				Findings.push_back(std::move(f));
			}

			void NoteAny(const Luau::Location& location, const char* what, bool inferred = false)
			{
				if (Generated(location))
					return;
				NoteAnyAt(ToSource(location), what, inferred);
			}

			// At a source range (the line is the Luau line too: the
			// translation keeps lines).
			void NoteAnyAt(const Range& at, const char* what, bool inferred)
			{
				const int line = at.Begin.Line;
				if (auto exempt = m_Exempt.find(line); exempt != m_Exempt.end())
				{
					exempt->second = true;
					return;
				}
				if (!m_AnyLines.insert(line).second)
					return;
				Finding f;
				f.At = at;
				f.Code = "NoAny";
				f.Message = std::string(what) + " - strict typing allows any only with a line exemption: // allow-any: <reason>";
				f.Inferred = inferred;
				Findings.push_back(std::move(f));
			}

			void CheckConstTarget(Luau::AstExpr* target)
			{
				if (Luau::AstExprLocal* local = target->as<Luau::AstExprLocal>())
					if (m_Consts.count(local->local))
						Note(target->location, "ConstAssign", "'" + NameOf(local->local->name) + "' is const and cannot be assigned");
				// A member of an enum's table (the translation names its type
				// `__cluau_enum_<Name>`): the table is frozen.
				Luau::AstExpr* object = nullptr;
				if (Luau::AstExprIndexName* index = target->as<Luau::AstExprIndexName>())
					object = index->expr;
				else if (Luau::AstExprIndexExpr* index = target->as<Luau::AstExprIndexExpr>())
					object = index->expr;
				const Luau::TypeId* type = object ? m_Module.astTypes.find(object) : nullptr;
				const Luau::TableType* table = type ? Luau::get<Luau::TableType>(Luau::follow(*type)) : nullptr;
				constexpr std::string_view kEnum = "__cluau_enum_";
				if (table && table->name && table->name->rfind(kEnum, 0) == 0)
					Note(target->location, "EnumAssign", "'" + table->name->substr(kEnum.size()) + "' is an enum, whose members cannot be assigned");
			}

			void CheckReturn(Luau::AstExprFunction* fn, const Luau::Location& nameLocation)
			{
				if (fn->returnAnnotation)
					return;
				ReturnFinder finder;
				fn->body->visit(&finder);
				if (finder.Found)
					Note(nameLocation, "AnnotateReturn", "this function returns a value: annotate its return type (strict typing)");
			}

			const Luau::Module& m_Module;
			const TranslateResult& m_Translation;
			std::map<int, bool> m_Exempt; // line -> used
			std::set<std::pair<int, int>> m_ConstPositions;
			std::set<Luau::AstLocal*> m_Consts;
			std::set<int> m_AnyLines;
			std::set<const Luau::AstExprFunction*> m_Declared; // the functions of function statements
			std::set<const Luau::AstExprFunction*> m_Untyped;  // declared without a type: their parameters are annotated
		};

	} // namespace

	std::vector<Finding> Run(const Luau::SourceModule& source, const Luau::Module& module, const TranslateResult& translation)
	{
		Rules rules(module, translation);
		if (source.root)
			source.root->visit(&rules);
		rules.NoteClassMembers();
		rules.Finish();
		return std::move(rules.Findings);
	}

} // namespace cluau::check
