#pragma once
#include "../helper/ShortcutHub.h"
#include "../render/TextRenderObject.h"
#include "Control.h"

#include <cru/base/Event.h>
#include <cru/base/StringUtil.h>
#include <cru/platform/gui/InputMethod.h>
#include <cru/platform/gui/UiApplication.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace cru::ui::render {
class TextRenderObject;
class ScrollRenderObject;
}  // namespace cru::ui::render

namespace cru::ui::components {
class PopupMenu;
}

namespace cru::ui::controls {
constexpr int kDefaultCaretBlinkDuration = 500;

struct CRU_UI_API ITextHostControl : virtual Interface {
  virtual render::TextRenderObject* GetTextRenderObject() = 0;
  // May return nullptr.
  virtual render::ScrollRenderObject* GetScrollRenderObject() = 0;
};

class CRU_UI_API TextHostControlService : public Object {
 private:
  constexpr static auto kLogTag = "cru::ui::controls::TextControlService";

 public:
  TextHostControlService(Control* control);
  ~TextHostControlService();

 public:
  bool IsEnabled() { return enable_; }
  void SetEnabled(bool enable);

  bool IsEditable() { return this->editable_; }
  void SetEditable(bool editable);

  bool IsContextMenuEnabled() { return this->context_menu_enabled_; }
  void SetContextMenuEnabled(bool enabled);

  bool IsMultiLine() { return this->multi_line_; }
  // If text contains line feed characters, it will be converted to space.
  void SetMultiLine(bool multi_line);

  std::string GetText() { return this->text_; }
  std::string_view GetTextView() { return this->text_; }
  void SetText(std::string text, bool stop_composition = false);

  void CancelComposition();

  std::optional<platform::gui::CompositionText> GetCompositionInfo();

  bool IsCaretVisible() { return caret_visible_; }
  void SetCaretVisible(bool visible);

  int GetCaretBlinkDuration() { return caret_blink_duration_; }
  void SetCaretBlinkDuration(int milliseconds);

  Index GetCaretPosition() { return selection_.GetEnd(); }
  TextRange GetSelection() { return selection_; }

  std::string_view GetSelectedText();

  Index NextNCharPosition(Index count);
  Index NextNCharPosition(Index count, Index position);
  Index PreviousNCharPosition(Index count);
  Index PreviousNCharPosition(Index count, Index position);
  Index NextNWordPosition(Index count);
  Index NextNWordPosition(Index count, Index position);
  Index PreviousNWordPosition(Index count);
  Index PreviousNWordPosition(Index count, Index position);

  void SetSelection(Index caret_position);
  void SetSelection(TextRange selection, bool scroll_to_caret = true);

  void SelectAll();

  void ChangeSelectionEnd(Index new_end);
  void AbortSelection();

  // If some text is selected, then they are deleted first. Then insert text
  // into caret position.
  void ReplaceSelectedText(std::string_view text);

  /**
   * You can only call this when there is no selection.
   */
  void DeleteTextToFromCaret(Index to_position);

  void ScrollToCaret();

  void Cut();
  void Copy();
  void Paste();

  IEvent<>* TextChangeEvent() { return &text_change_event_; }

  render::TextRenderObject* GetTextRenderObject();
  render::ScrollRenderObject* GetScrollRenderObject();

 private:
  enum class MouseSelectionState { None, Character, Word };

  // May return nullptr.
  platform::gui::IInputMethodContext* GetInputMethodContext();

  void CoerceSelection();

  void SetupCaret();
  void TearDownCaret();

  void SyncTextRenderObject();

  void UpdateInputMethodPosition();

  TextRange GetCharacterRangeAtPosition(Index position);
  TextRange GetWordRangeAtPosition(Index position);
  void ChangeCharacterSelectionEnd(Index position);
  void ChangeWordSelectionEnd(Index position);

  int NextMouseClickCount(const Point& point,
                          std::chrono::steady_clock::time_point time);
  bool IsWithinMultipleClickPositionOffsetThreshold(const Point& point) const;
  void ResetMouseClickCount();

  bool IsMouseSelecting() const;
  bool IsMouseSelectingByWord() const;

  template <typename TArgs>
  void SetupOneHandler(events::RoutedEvent<TArgs>* (Control::*event)(),
                       void (TextHostControlService::*handler)(
                           typename events::RoutedEvent<TArgs>::EventArgs)) {
    this->event_guard_ += (this->control_->*event)()->Bubble()->AddHandler(
        std::bind(handler, this, std::placeholders::_1));
  }

  template <typename... TArgs>
  void SetupOneHandler(IEvent<TArgs...>* (Control::*event)(),
                       void (TextHostControlService::*handler)(TArgs...)) {
    this->event_guard_ += (this->control_->*event)()->AddHandler(
        [this, handler](TArgs... args) {
          (this->*handler)(std::forward<TArgs>(args)...);
        });
  }

  void MouseMoveHandler(events::MouseEventArgs& args);
  void MouseDownHandler(events::MouseButtonEventArgs& args);
  void MouseUpHandler(events::MouseButtonEventArgs& args);
  void CompositionStartHandler();
  void CompositionHandler(const platform::gui::CompositionText& args);
  void CompositionEndHandler();
  void TextInputHandler(const std::string& args);
  void GainFocusHandler(events::FocusChangeEventArgs& args);
  void LoseFocusHandler(events::FocusChangeEventArgs& args);

  void SetUpShortcuts();

  enum ContextMenuItem : unsigned {
    kSelectAll = 0b1,
    kCut = 0b10,
    kCopy = 0b100,
    kPaste = 0b1000
  };

  void OpenContextMenu(const Point& position, ContextMenuItem items);

 private:
  Control* control_;
  ITextHostControl* text_host_control_;

  Event<> text_change_event_;

  EventHandlerRevokerListGuard event_guard_;
  EventHandlerRevokerListGuard input_method_context_event_guard_;

  std::string text_;
  TextRange selection_;
  std::optional<platform::gui::CompositionText> composition_text_;
  cru::string::StringBreakIterator string_break_iterator_;

  bool enable_ = false;
  bool editable_ = false;
  bool multi_line_ = false;
  bool context_menu_enabled_ = true;

  bool caret_visible_ = false;
  platform::gui::TimerAutoCanceler caret_timer_canceler_;
  int caret_blink_duration_ = kDefaultCaretBlinkDuration;

  platform::gui::TimerAutoCanceler scroll_to_caret_timer_canceler_;

  helper::ShortcutHub shortcut_hub_;

  // None means left mouse is not down for text selection.
  MouseSelectionState mouse_selection_state_ = MouseSelectionState::None;

  int multiple_click_count_ = 0;
  Point last_click_point_;
  std::chrono::steady_clock::time_point last_click_time_{};

  std::unique_ptr<components::PopupMenu> context_menu_;
};
}  // namespace cru::ui::controls
