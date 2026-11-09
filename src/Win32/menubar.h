/************************************************************************
 *
 *  WPlayer - Menu bar
 *
 *  FILE:      menubar.h
 *
 *  PURPOSE:   A painted top-level menu (File, View, Playback, Options,
 *             Help) that opens native popup menus. It behaves like a
 *             Win32 menu bar: Alt or F10 enters keyboard mode, Alt+letter
 *             opens by mnemonic, Left/Right and hovering move between open
 *             menus.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include "panel.h"

namespace wplayer {

class MenuBar : public Panel {
public:
  HWND Create(HWND parent, std::vector<std::wstring> titles);
  static constexpr float BarHeight = 22;
  // Builds the popup for a title; the menu bar destroys it afterwards.
  std::function<HMENU(int index)> onBuild;
  std::function<void(UINT command)> onCommand;
  // Alt / F10 alone.
  void EnterKeyboardMode();
  // Alt+letter: the title whose access key it is, or -1.
  int MnemonicIndex(wchar_t key) const;
  void OpenByIndex(int index);
  bool KeyboardMode() const { return keyboard; }

protected:
  void OnPaint(Canvas& canvas) override;
  void OnLayout() override;
  bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) override;

private:
  struct Title {
    std::wstring text;    // without '&'
    size_t mnemonic = 0;  // index of the underlined character
    RectF rect;
  };
  int TitleAt(float x, float y) const;
  void Track(int index, bool selectFirst);
  void ExitKeyboardMode();
  static LRESULT CALLBACK Filter(int code, WPARAM wParam, LPARAM lParam);
  std::vector<Title> titles;
  int hotIndex = -1;
  int openIndex = -1;
  int switchTo = -1;
  bool switchByKeyboard = false;
  bool keyboard = false;
  HWND previousFocus = nullptr;
  HMENU topMenu = nullptr;
  HMENU selectedMenu = nullptr;
  bool selectedIsPopup = false;
  HHOOK hook = nullptr;
  static MenuBar* tracking;
};

} // namespace wplayer
