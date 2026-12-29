#pragma once
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ms {

using Obj = void*;
using Type = const void*;
using Prop = const void*;

struct Point { float x = 0, y = 0; };
struct Thickness { float left = 0, top = 0, right = 0, bottom = 0; };
struct Color { float r = 0, g = 0, b = 0, a = 1; };

struct FixedString {
    std::uint32_t length;
    std::uint32_t flags;
    char data[24];
};

enum Visibility : int { kVisibilityCollapsed = 0, kVisibilityHidden = 1, kVisibilityVisible = 2 };

// Resolved Noesis exports.
#define MS_NOESIS_FUNCTIONS(X) \
    X(addRef, int (*)(Obj), "?AddReference@BaseRefCounted@Noesis@@QEBAHXZ") \
    X(release, int (*)(Obj), "?Release@BaseRefCounted@Noesis@@QEBAHXZ") \
    X(allocate, void* (*)(std::size_t), "??2BaseObject@Noesis@@SAPEAX_K@Z") \
    X(freeObject, void (*)(void*), "??3BaseObject@Noesis@@SAXPEAX@Z") \
    X(dealloc, void (*)(void*), "?Dealloc@Noesis@@YAXPEAX@Z") \
    X(typeName, const char* (*)(Type), "?GetName@Type@Noesis@@QEBAPEBDXZ") \
    X(isDescendant, bool (*)(Type, Type), "?IsDescendantOf@TypeClass@Noesis@@QEBA_NPEBV12@@Z") \
    X(addString, std::uint32_t (*)(const char*), "?AddString@SymbolManager@Noesis@@YAIPEBD@Z") \
    X(createComponent, Obj* (*)(Obj*, std::uint32_t), "?CreateComponent@Factory@Noesis@@YA?AV?$Ptr@VBaseComponent@Noesis@@@2@VSymbol@2@@Z") \
    X(isRegistered, bool (*)(std::uint32_t), "?IsComponentRegistered@Factory@Noesis@@YA_NVSymbol@2@@Z") \
    X(findProp, Prop (*)(Type, std::uint32_t), "?FindDependencyProperty@Noesis@@YAPEBVDependencyProperty@1@PEBVTypeClass@1@VSymbol@1@@Z") \
    X(propType, Type (*)(Prop), "?GetType@DependencyProperty@Noesis@@QEBAPEBVType@2@XZ") \
    X(propReadOnly, bool (*)(Prop), "?IsReadOnly@DependencyProperty@Noesis@@QEBA_NXZ") \
    X(setString, void (*)(Obj, Prop, const char*, int, bool), "?SetValue_Str@DependencyObject@Noesis@@AEAAXPEBVDependencyProperty@2@PEBDW4Destination@Value@2@_N@Z") \
    X(setObject, void (*)(Obj, Prop, Obj, int, bool), "?SetValue_Obj@DependencyObject@Noesis@@AEAAXPEBVDependencyProperty@2@PEAVBaseComponent@2@W4Destination@Value@2@_N@Z") \
    X(setValueObject, void (*)(Obj, Prop, Obj), "?SetValueObject@DependencyObject@Noesis@@QEAAXPEBVDependencyProperty@2@PEAVBaseComponent@2@@Z") \
    X(getValueObject, Obj* (*)(Obj, Obj*, Prop), "?GetValueObject@DependencyObject@Noesis@@QEBA?AV?$Ptr@VBaseComponent@Noesis@@@2@PEBVDependencyProperty@2@@Z") \
    X(children, Obj (*)(Obj), "?GetChildren@Panel@Noesis@@QEBAPEAVUIElementCollection@2@XZ") \
    X(isItemsHost, bool (*)(Obj), "?GetIsItemsHost@Panel@Noesis@@QEBA_NXZ") \
    X(add, int (*)(Obj, Obj), "?Add@BaseCollection@Noesis@@IEAAHPEAVBaseComponent@2@@Z") \
    X(insert, void (*)(Obj, unsigned, Obj), "?Insert@BaseCollection@Noesis@@IEAAXIPEAVBaseComponent@2@@Z") \
    X(remove, bool (*)(Obj, Obj), "?Remove@BaseCollection@Noesis@@IEAA_NPEBVBaseComponent@2@@Z") \
    X(count, int (*)(void*), "?Count@BaseCollection@Noesis@@UEBAHXZ") \
    X(getAt, Obj* (*)(void*, Obj*, unsigned), "?GetComponent@BaseCollection@Noesis@@UEBA?AV?$Ptr@VBaseComponent@Noesis@@@2@I@Z") \
    X(logicalCount, unsigned (*)(Obj), "?GetChildrenCount@LogicalTreeHelper@Noesis@@SAIPEBVFrameworkElement@2@@Z") \
    X(logicalChild, Obj* (*)(Obj*, Obj, unsigned), "?GetChild@LogicalTreeHelper@Noesis@@SA?AV?$Ptr@VBaseComponent@Noesis@@@2@PEBVFrameworkElement@2@I@Z") \
    X(visualCount, unsigned (*)(Obj), "?GetChildrenCount@VisualTreeHelper@Noesis@@SAIPEBVVisual@2@@Z") \
    X(visualChild, Obj (*)(Obj, unsigned), "?GetChild@VisualTreeHelper@Noesis@@SAPEAVVisual@2@PEBV32@I@Z") \
    X(visualParent, Obj (*)(Obj), "?GetParent@VisualTreeHelper@Noesis@@SAPEAVVisual@2@PEBV32@@Z") \
    X(parent, Obj (*)(Obj), "?GetParent@FrameworkElement@Noesis@@QEBAPEAV12@XZ") \
    X(parseXaml, Obj* (*)(Obj*, const char*), "?ParseXaml@GUI@Noesis@@YA?AV?$Ptr@VBaseComponent@Noesis@@@2@PEBD@Z") \
    X(name, const char* (*)(Obj), "?GetName@FrameworkElement@Noesis@@QEBAPEBDXZ") \
    X(visibility, int (*)(Obj), "?GetVisibility@UIElement@Noesis@@QEBA?AW4Visibility@2@XZ") \
    X(setVisibility, void (*)(Obj, int), "?SetVisibility@UIElement@Noesis@@QEAAXW4Visibility@2@@Z") \
    X(isVisible, bool (*)(Obj), "?GetIsVisible@UIElement@Noesis@@QEBA_NXZ") \
    X(checkAccess, bool (*)(Obj), "?CheckAccess@DispatcherObject@Noesis@@QEBA_NXZ") \
    X(connected, bool (*)(Obj), "?IsConnectedToView@Visual@Noesis@@QEBA_NXZ") \
    X(focus, bool (*)(Obj), "?Focus@UIElement@Noesis@@QEAA_NXZ") \
    X(setFocusable, void (*)(Obj, bool), "?SetFocusable@UIElement@Noesis@@QEAAX_N@Z") \
    X(keyboard, Obj (*)(Obj), "?GetKeyboard@UIElement@Noesis@@QEBAPEAVKeyboard@2@XZ") \
    X(focused, Obj (*)(Obj), "?GetFocused@Keyboard@Noesis@@QEBAPEAVUIElement@2@XZ") \
    X(isFocusable, bool (*)(Obj, Obj), "?IsFocusable@Keyboard@Noesis@@QEBA_NPEAVUIElement@2@@Z") \
    X(hAlign, int (*)(Obj), "?GetHorizontalAlignment@FrameworkElement@Noesis@@QEBA?AW4HorizontalAlignment@2@XZ") \
    X(setHAlign, void (*)(Obj, int), "?SetHorizontalAlignment@FrameworkElement@Noesis@@QEAAXW4HorizontalAlignment@2@@Z") \
    X(setVAlign, void (*)(Obj, int), "?SetVerticalAlignment@FrameworkElement@Noesis@@QEAAXW4VerticalAlignment@2@@Z") \
    X(width, float (*)(Obj), "?GetWidth@FrameworkElement@Noesis@@QEBAMXZ") \
    X(setWidth, void (*)(Obj, float), "?SetWidth@FrameworkElement@Noesis@@QEAAXM@Z") \
    X(actualWidth, float (*)(Obj), "?GetActualWidth@FrameworkElement@Noesis@@QEBAMXZ") \
    X(actualHeight, float (*)(Obj), "?GetActualHeight@FrameworkElement@Noesis@@QEBAMXZ") \
    X(bringIntoView, void (*)(Obj), "?BringIntoView@FrameworkElement@Noesis@@QEAAXXZ") \
    X(style, Obj (*)(Obj), "?GetStyle@FrameworkElement@Noesis@@QEBAPEAVStyle@2@XZ") \
    X(setStyle, void (*)(Obj, Obj), "?SetStyle@FrameworkElement@Noesis@@QEAAXPEAVStyle@2@@Z") \
    X(styleTarget, Type (*)(Obj), "?GetTargetType@Style@Noesis@@QEBAPEBVType@2@XZ") \
    X(setRowSpan, void (*)(Obj, int), "?SetRowSpan@Grid@Noesis@@SAXPEAVDependencyObject@2@H@Z") \
    X(setColumnSpan, void (*)(Obj, int), "?SetColumnSpan@Grid@Noesis@@SAXPEAVDependencyObject@2@H@Z") \
    X(orientation, int (*)(Obj), "?GetOrientation@StackPanel@Noesis@@QEBA?AW4Orientation@2@XZ") \
    X(setText, void (*)(Obj, const char*), "?SetText@TextBlock@Noesis@@QEAAXPEBD@Z") \
    X(setContentText, void (*)(Obj, const char*), "?SetContent@ContentControl@Noesis@@QEAAXPEBD@Z") \
    X(content, Obj (*)(Obj), "?GetContent@ContentControl@Noesis@@QEBAPEAVBaseComponent@2@XZ") \
    X(value, float (*)(Obj), "?GetValue@RangeBase@Noesis@@QEBAMXZ") \
    X(setValue, void (*)(Obj, float), "?SetValue@RangeBase@Noesis@@QEAAXM@Z") \
    X(setMinimum, void (*)(Obj, float), "?SetMinimum@RangeBase@Noesis@@QEAAXM@Z") \
    X(setMaximum, void (*)(Obj, float), "?SetMaximum@RangeBase@Noesis@@QEAAXM@Z") \
    X(setSmallChange, void (*)(Obj, float), "?SetSmallChange@RangeBase@Noesis@@QEAAXM@Z") \
    X(setLargeChange, void (*)(Obj, float), "?SetLargeChange@RangeBase@Noesis@@QEAAXM@Z") \
    X(setTick, void (*)(Obj, float), "?SetTickFrequency@Slider@Noesis@@QEAAXM@Z") \
    X(setSnap, void (*)(Obj, bool), "?SetIsSnapToTickEnabled@Slider@Noesis@@QEAAX_N@Z") \
    X(setCommand, void (*)(Obj, void*), "?SetCommand@BaseButton@Noesis@@QEAAXPEAUICommand@2@@Z") \
    X(scrollTop, void (*)(Obj), "?ScrollToTop@ScrollViewer@Noesis@@QEAAXXZ") \
    X(setTickPlacement, void (*)(Obj, int), "?SetTickPlacement@Slider@Noesis@@QEAAXW4TickPlacement@2@@Z") \
    X(setSelected, void (*)(Obj, int), "?SetSelectedIndex@Selector@Noesis@@QEAAXH@Z") \
    X(selectedItem, Obj (*)(Obj), "?GetSelectedItem@Selector@Noesis@@QEBAPEAVBaseComponent@2@XZ") \
    X(items, Obj (*)(Obj), "?GetItems@ItemsControl@Noesis@@QEBAPEAVItemCollection@2@XZ") \
    X(itemsReadOnly, bool (*)(Obj), "?IsReadOnly@ItemCollection@Noesis@@QEBA_NXZ") \
    X(itemCount, int (*)(void*), "?Count@ItemCollection@Noesis@@UEBAHXZ") \
    X(itemAt, Obj* (*)(Obj, Obj*, unsigned), "?GetItemAt@ItemCollection@Noesis@@QEBA?AV?$Ptr@VBaseComponent@Noesis@@@2@I@Z") \
    X(addItem, int (*)(Obj, Obj), "?Add@ItemCollection@Noesis@@QEAAHPEAVBaseComponent@2@@Z") \
    X(insertItem, void (*)(Obj, unsigned, Obj), "?Insert@ItemCollection@Noesis@@QEAAXIPEAVBaseComponent@2@@Z") \
    X(focusWithin, bool (*)(Obj), "?GetIsKeyboardFocusWithin@UIElement@Noesis@@QEBA_NXZ") \
    X(layoutTransform, Obj (*)(Obj), "?GetLayoutTransform@FrameworkElement@Noesis@@QEBAPEAVTransform@2@XZ") \
    X(setLayoutTransform, void (*)(Obj, Obj), "?SetLayoutTransform@FrameworkElement@Noesis@@QEAAXPEAVTransform@2@@Z") \
    X(desiredSize, const Point* (*)(Obj), "?GetDesiredSize@UIElement@Noesis@@QEBAAEBUSize@2@XZ") \
    X(removeItem, bool (*)(Obj, Obj), "?Remove@ItemCollection@Noesis@@QEAA_NPEBVBaseComponent@2@@Z") \
    X(header, Obj (*)(Obj), "?GetHeader@HeaderedContentControl@Noesis@@QEBAPEAVBaseComponent@2@XZ") \
    X(setHeaderText, void (*)(Obj, const char*), "?SetHeader@HeaderedContentControl@Noesis@@QEAAXPEBD@Z") \
    X(setContent, void (*)(Obj, Obj), "?SetContent@ContentControl@Noesis@@QEAAXPEAVBaseComponent@2@@Z") \
    X(findResource, Obj (*)(Obj, const char*), "?FindResource@FrameworkElement@Noesis@@QEBAPEAVBaseComponent@2@PEBD@Z") \
    X(setEnabled, void (*)(Obj, bool), "?SetIsEnabled@UIElement@Noesis@@QEAAX_N@Z") \
    X(setHitTest, void (*)(Obj, bool), "?SetIsHitTestVisible@UIElement@Noesis@@QEAAX_N@Z") \
    X(fontSize, float (*)(Obj), "?GetFontSize@TextBlock@Noesis@@QEBAMXZ") \
    X(setFontSize, void (*)(Obj, float), "?SetFontSize@TextBlock@Noesis@@QEAAXM@Z") \
    X(setColor, void (*)(Obj, const Color*), "?SetColor@SolidColorBrush@Noesis@@QEAAXAEBUColor@2@@Z") \
    X(fontFamily, Obj (*)(Obj), "?GetFontFamily@TextBlock@Noesis@@QEBAPEAVFontFamily@2@XZ") \
    X(setFontFamily, void (*)(Obj, Obj), "?SetFontFamily@TextBlock@Noesis@@QEAAXPEAVFontFamily@2@@Z") \
    X(commandCtor, Obj (*)(Obj), "??0BaseCommand@Noesis@@QEAA@XZ") \
    X(commandDtor, void (*)(Obj), "??1BaseCommand@Noesis@@UEAA@XZ") \
    X(setErrorHandler, ErrorHandler (*)(ErrorHandler), "?SetErrorHandler@Noesis@@YAP6AXPEBDI0_N@ZP6AX0I01@Z@Z")

#define MS_NOESIS_TYPES(X) \
    X(frameworkElement, "FrameworkElement") X(uiElement, "UIElement") X(visual, "Visual") \
    X(panel, "Panel") X(grid, "Grid") X(stackPanel, "StackPanel") \
    X(textBlock, "TextBlock") X(contentControl, "ContentControl") X(slider, "Slider") \
    X(baseButton, "BaseButton") X(scrollViewer, "ScrollViewer") X(itemsControl, "ItemsControl") \
    X(tabControl, "TabControl") X(tabItem, "TabItem") X(styleType, "Style") \
    X(baseCommand, "BaseCommand")

template <class T> using identity_t = T;
using ErrorHandler = void (*)(const char* file, std::uint32_t line, const char* message, bool fatal);

struct Noesis {
#define DECL(field, type, export) identity_t<type> field = nullptr;
    MS_NOESIS_FUNCTIONS(DECL)
#undef DECL
#define DECL_TYPE(field, name) Type field = nullptr;
    MS_NOESIS_TYPES(DECL_TYPE)
#undef DECL_TYPE
    void** commandTable = nullptr;
    void** icommandTable = nullptr;
    HMODULE module = nullptr;

    // Resolves exports. Types are looked up later on the UI thread with LoadTypes.
    bool Load(HMODULE noesis, std::string& missing);
    void LoadTypes();
    Prop ExportedProp(const char* symbol) const;
};
extern Noesis ui;

// Owning reference to a Noesis object.
class Ref {
public:
    Ref() = default;
    static Ref Adopt(Obj o) { Ref r; r.p_ = o; return r; }
    static Ref Retain(Obj o) { if (o) ui.addRef(o); return Adopt(o); }
    Ref(const Ref& o) : p_(o.p_) { if (p_) ui.addRef(p_); }
    Ref(Ref&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    Ref& operator=(Ref o) noexcept { std::swap(p_, o.p_); return *this; }
    ~Ref() { if (p_) ui.release(p_); }
    Obj get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void reset() { if (p_) { Obj o = p_; p_ = nullptr; ui.release(o); } }
private:
    Obj p_ = nullptr;
};

Type TypeOf(Obj o);
bool Is(Obj o, Type t);
std::string TypeName(Obj o);
std::string ToString(Obj o);
Ref Create(const char* typeName);
Ref Parse(const std::string& xaml);
Prop FindProp(Obj o, const char* name);
Ref GetObject(Obj o, Prop p);
std::string GetText(Obj o, const char* name);
bool SetText(Obj o, const char* name, const char* value);
bool SetObject(Obj o, const char* name, Obj value);
bool SetBool(Obj o, const char* name, bool value);

int ChildCount(Obj panel);
Obj ChildAt(Obj panel, int index);
void AddChild(Obj panel, Obj child);
void InsertChild(Obj panel, int index, Obj child);
bool RemoveChild(Obj panel, Obj child);
std::vector<Obj> LogicalChildren(Obj e);
void WalkLogical(Obj root, const std::function<bool(Obj, int)>& visit, int maxDepth = 64);
void WalkVisual(Obj root, const std::function<bool(Obj, int)>& visit, int maxDepth = 96);

// A Noesis command backed by a C++ callback.
Obj CreateCommand(std::function<void(Obj)> callback);
void* ICommandOf(Obj command);
void DisableCommand(Obj command);

// While active, Noesis errors raised by our own calls are recorded and swallowed.
class ErrorGuard {
public:
    using Sink = void (*)(const char*);
    explicit ErrorGuard(Sink sink);
    ~ErrorGuard();
    int Errors() const;
    ErrorGuard(const ErrorGuard&) = delete;
    ErrorGuard& operator=(const ErrorGuard&) = delete;
private:
    int start_;
    bool owner_;
};

} // namespace ms
