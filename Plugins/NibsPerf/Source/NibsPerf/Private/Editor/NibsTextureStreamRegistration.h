#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

namespace NibsTextureStream
{
	/** 注册停靠标签页 + Tools 菜单入口。 */
	void RegisterPanel();

	/** 反注册（模块关闭 / 热重载时清理，避免菜单指向已卸载的代码）。 */
	void UnregisterPanel();
}

#endif // WITH_EDITOR