#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @class GameSelection
     * @brief 이 프로세스가 돌리는 게임입니다 — 이름과 그 게임의 프리셋 · 서버 설정 경로를 줍니다.
     * @details 게임은 하나다(Hub, `config::kGameName`). 실행 파일 옆 파일에서 읽지 않는다.
     */
    class SW_API GameSelection
    {
    public:
        /** @brief 게임 이름입니다. */
        static string getName();
        /** @brief 게임 프리셋 경로(`Config/Game/<이름>.json`)입니다. */
        static string getConfigPath();
        /** @brief 게임의 전용 서버 운영 설정 경로(`Config/Server/<이름>.json`)입니다. 파일이 없을 수 있다(서버가 없는 게임). */
        static string getServerConfigPath();

    private:
        /** @brief @p folder 아래 `<게임 이름>.json` 경로입니다(프리셋 · 서버 설정이 함께 쓴다). */
        static string makePresetPath( string_view folder );
    };
} // namespace sw
