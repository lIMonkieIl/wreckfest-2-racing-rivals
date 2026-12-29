#include "noesis.h"

#include <cstdio>
#include <cstring>
#include <new>

namespace ms {

Noesis ui;

bool Noesis::Load(HMODULE noesis, std::string& missing) {
    module = noesis;
    bool ok = true;
    auto get = [&](const char* symbol) -> FARPROC {
        FARPROC p = noesis ? GetProcAddress(noesis, symbol) : nullptr;
        if (!p) {
            if (ok) missing = symbol;
            ok = false;
        }
        return p;
    };
#define LOAD(field, type, symbol) field = reinterpret_cast<decltype(field)>(get(symbol));
    MS_NOESIS_FUNCTIONS(LOAD)
#undef LOAD
#define CHECK_TYPE(field, cls) get("?StaticGetClassType@" cls "@Noesis@@SAPEBVTypeClass@2@PEAU?$TypeTag@V" cls "@Noesis@@@2@@Z");
    MS_NOESIS_TYPES(CHECK_TYPE)
#undef CHECK_TYPE
    commandTable = reinterpret_cast<void**>(get("??_7BaseCommand@Noesis@@6BBaseComponent@1@@"));
    icommandTable = reinterpret_cast<void**>(get("??_7BaseCommand@Noesis@@6BICommand@1@@"));
    return ok;
}

void Noesis::LoadTypes() {
#define LOAD_TYPE(field, cls) \
    if (!field) field = reinterpret_cast<Type (*)(void*)>(GetProcAddress(module, "?StaticGetClassType@" cls "@Noesis@@SAPEBVTypeClass@2@PEAU?$TypeTag@V" cls "@Noesis@@@2@@Z"))(nullptr);
    MS_NOESIS_TYPES(LOAD_TYPE)
#undef LOAD_TYPE
}

Prop Noesis::ExportedProp(const char* symbol) const {
    auto p = reinterpret_cast<Prop*>(GetProcAddress(module, symbol));
    return p ? *p : nullptr;
}

Type TypeOf(Obj o) {
    if (!o) return nullptr;
    auto table = *static_cast<void***>(o);
    return reinterpret_cast<Type (*)(Obj)>(table[2])(o);
}

bool Is(Obj o, Type t) {
    Type actual = TypeOf(o);
    return actual && t && (actual == t || ui.isDescendant(actual, t));
}

std::string TypeName(Obj o) {
    Type t = TypeOf(o);
    const char* n = t ? ui.typeName(t) : nullptr;
    return n ? n : "";
}

std::string ToString(Obj o) {
    if (!o) return {};
    FixedString s{};
    auto table = *static_cast<void***>(o);
    reinterpret_cast<FixedString* (*)(Obj, FixedString*)>(table[3])(o, &s);
    std::string out;
    if (s.flags & 0xFF000000u) {
        out.assign(s.data, s.length < sizeof(s.data) ? s.length : sizeof(s.data));
    } else {
        char* heap = nullptr;
        std::memcpy(&heap, s.data, sizeof(heap));
        if (heap) out.assign(heap, s.length);
        ui.dealloc(heap);
    }
    return out;
}

Ref Create(const char* typeName) {
    const std::uint32_t sym = ui.addString(typeName);
    if (!ui.isRegistered(sym)) return {};
    Obj o = nullptr;
    ui.createComponent(&o, sym);
    return Ref::Adopt(o);
}

Ref Parse(const std::string& xaml) {
    Obj o = nullptr;
    ui.parseXaml(&o, xaml.c_str());
    return Ref::Adopt(o);
}

Prop FindProp(Obj o, const char* name) {
    Type t = TypeOf(o);
    return t ? ui.findProp(t, ui.addString(name)) : nullptr;
}

Ref GetObject(Obj o, Prop p) {
    if (!o || !p) return {};
    Obj v = nullptr;
    ui.getValueObject(o, &v, p);
    return Ref::Adopt(v);
}

std::string GetText(Obj o, const char* name) {
    Prop p = FindProp(o, name);
    if (!p) return {};
    Ref v = GetObject(o, p);
    return v ? ToString(v.get()) : std::string();
}

namespace {
bool PropIs(Prop p, const char* typeName) {
    Type t = ui.propType(p);
    const char* n = t ? ui.typeName(t) : nullptr;
    return n && std::strcmp(n, typeName) == 0;
}
} // namespace

bool SetText(Obj o, const char* name, const char* value) {
    Prop p = FindProp(o, name);
    if (!p || ui.propReadOnly(p) || !PropIs(p, "String")) return false;
    ui.setString(o, p, value ? value : "", 0, false);
    return true;
}

bool SetObject(Obj o, const char* name, Obj value) {
    Prop p = FindProp(o, name);
    if (!p || ui.propReadOnly(p)) return false;
    if (value && (ui.propType(p) != ui.baseCommand || !Is(value, ui.baseCommand))) return false;
    ui.setObject(o, p, value, 0, false);
    return true;
}

bool SetBool(Obj o, const char* name, bool value) {
    Prop p = FindProp(o, name);
    if (!p || ui.propReadOnly(p) || !PropIs(p, "Bool")) return false;
    Ref holder = Parse(std::string(R"(<Border xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Focusable=")") +
                       (value ? "True" : "False") + R"("/>)");
    Ref boxed = GetObject(holder.get(), FindProp(holder.get(), "Focusable"));
    if (!boxed) return false;
    ui.setValueObject(o, p, boxed.get());
    return true;
}

namespace {
void* ListOf(Obj collection) { return static_cast<char*>(collection) + 0x18; }
}

int ChildCount(Obj panel) {
    Obj c = ui.children(panel);
    return c ? ui.count(ListOf(c)) : 0;
}

Obj ChildAt(Obj panel, int index) {
    Obj c = ui.children(panel);
    if (!c || index < 0 || index >= ui.count(ListOf(c))) return nullptr;
    Obj child = nullptr;
    ui.getAt(ListOf(c), &child, static_cast<unsigned>(index));
    if (child) ui.release(child); // The collection keeps it alive.
    return child;
}

void AddChild(Obj panel, Obj child) { ui.add(ui.children(panel), child); }
void InsertChild(Obj panel, int index, Obj child) { ui.insert(ui.children(panel), static_cast<unsigned>(index), child); }
bool RemoveChild(Obj panel, Obj child) { return ui.remove(ui.children(panel), child); }

std::vector<Obj> LogicalChildren(Obj e) {
    std::vector<Obj> out;
    if (!Is(e, ui.frameworkElement)) return out;
    const unsigned n = ui.logicalCount(e);
    for (unsigned i = 0; i < n && i < 4096; ++i) {
        Obj child = nullptr;
        ui.logicalChild(&child, e, i);
        if (!child) continue;
        ui.release(child);
        out.push_back(child);
    }
    return out;
}

namespace {
void WalkL(Obj o, int depth, int maxDepth, const std::function<bool(Obj, int)>& visit) {
    if (!o || depth > maxDepth || !Is(o, ui.frameworkElement)) return;
    if (!visit(o, depth)) return;
    for (Obj c : LogicalChildren(o)) WalkL(c, depth + 1, maxDepth, visit);
}
void WalkV(Obj o, int depth, int maxDepth, const std::function<bool(Obj, int)>& visit) {
    if (!o || depth > maxDepth || !Is(o, ui.visual)) return;
    if (!visit(o, depth)) return;
    const unsigned n = ui.visualCount(o);
    for (unsigned i = 0; i < n && i < 4096; ++i) WalkV(ui.visualChild(o, i), depth + 1, maxDepth, visit);
}
} // namespace

void WalkLogical(Obj root, const std::function<bool(Obj, int)>& visit, int maxDepth) { WalkL(root, 0, maxDepth, visit); }
void WalkVisual(Obj root, const std::function<bool(Obj, int)>& visit, int maxDepth) { WalkV(root, 0, maxDepth, visit); }

namespace {
struct Command {
    alignas(16) unsigned char base[0x40];
    std::function<void(Obj)>* callback;
};

void** commandVt = nullptr;
void** icommandVt = nullptr;

void* CommandDestroy(Command* c, unsigned flags) {
    delete c->callback;
    c->callback = nullptr;
    ui.commandDtor(c);
    if (flags & 1) ui.freeObject(c);
    return c;
}
Command* FromI(void* i) { return reinterpret_cast<Command*>(static_cast<char*>(i) - 0x18); }
void* ICommandDestroy(void* i, unsigned flags) { return CommandDestroy(FromI(i), flags); }
bool CanExecute(void* i, Obj) { return FromI(i)->callback != nullptr; }
void Execute(void* i, Obj param) {
    Command* c = FromI(i);
    if (!c->callback) return;
    auto cb = *c->callback;
    try { cb(param); } catch (...) {}
}
} // namespace

Obj CreateCommand(std::function<void(Obj)> callback) {
    if (!commandVt) {
        static void* a[5];
        static void* b[6];
        std::memcpy(a, ui.commandTable, sizeof(a));
        std::memcpy(b, ui.icommandTable, sizeof(b));
        a[0] = reinterpret_cast<void*>(&CommandDestroy);
        b[0] = reinterpret_cast<void*>(&ICommandDestroy);
        b[4] = reinterpret_cast<void*>(&CanExecute);
        b[5] = reinterpret_cast<void*>(&Execute);
        commandVt = a;
        icommandVt = b;
    }
    auto* c = static_cast<Command*>(ui.allocate(sizeof(Command)));
    if (!c) return nullptr;
    std::memset(static_cast<void*>(c), 0, sizeof(Command));
    ui.commandCtor(c);
    *reinterpret_cast<void***>(c->base) = commandVt;
    *reinterpret_cast<void***>(c->base + 0x18) = icommandVt;
    c->callback = new (std::nothrow) std::function<void(Obj)>(std::move(callback));
    return c;
}

void* ICommandOf(Obj command) { return command ? static_cast<char*>(command) + 0x18 : nullptr; }

void DisableCommand(Obj command) {
    if (!command) return;
    auto* c = static_cast<Command*>(command);
    delete c->callback;
    c->callback = nullptr;
}

namespace {
ErrorHandler previous = nullptr;
ErrorGuard::Sink sinkFn = nullptr;
int guardDepth = 0;
int errorCount = 0;
DWORD guardThread = 0;

void OnError(const char* file, std::uint32_t line, const char* message, bool fatal) {
    if (GetCurrentThreadId() != guardThread || fatal) {
        if (fatal && sinkFn) sinkFn(message ? message : "");
        if (previous) previous(file, line, message, fatal);
        return;
    }
    ++errorCount;
    if (sinkFn) sinkFn(message ? message : "");
}
} // namespace

ErrorGuard::ErrorGuard(Sink sink) : start_(errorCount), owner_(guardDepth == 0) {
    if (owner_) {
        sinkFn = sink;
        guardThread = GetCurrentThreadId();
        previous = ui.setErrorHandler(&OnError);
    }
    ++guardDepth;
}

ErrorGuard::~ErrorGuard() {
    if (--guardDepth == 0) {
        ui.setErrorHandler(previous);
        previous = nullptr;
        sinkFn = nullptr;
    }
}

int ErrorGuard::Errors() const { return errorCount - start_; }

} // namespace ms
