// LibreSprite
// Copyright (C) 2026  LibreSprite contributors
//
// This program is distributed under the terms of
// the End-User License Agreement for LibreSprite.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "app/commands/command.h"
#include "she/display.h"
#include "she/system.h"

namespace app {

// Minimiza la ventana principal (en AmigaOS 4, la iconifica).
class MinimizeWindowCommand : public Command {
public:
  MinimizeWindowCommand();
  Command* clone() const override { return new MinimizeWindowCommand(*this); }

protected:
  void onExecute(Context* context) override;
};

MinimizeWindowCommand::MinimizeWindowCommand()
  : Command("MinimizeWindow",
#ifdef __amigaos4__
            "Iconify",
#else
            "Minimize",
#endif
            CmdUIOnlyFlag)
{
}

void MinimizeWindowCommand::onExecute(Context* context)
{
  if (auto display = she::instance()->defaultDisplay())
    display->minimize();
}

Command* CommandFactory::createMinimizeWindowCommand()
{
  return new MinimizeWindowCommand;
}

} // namespace app
