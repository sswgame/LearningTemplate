#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @class GameSelection
     * @brief 이 프로세스가 돌리는 게임입니다 — 이름과 그 게임의 프리셋 · 서버 설정 경로를 줍니다.
     * @details 게임은 하나다(Playground). Dev: 빌드의 활성 게임(`Bin/Modules/ActiveGame.txt`, CMake 가 `SW_ACTIVE_GAME` 으로 쓴다), Shipping: 빌드 시점에 베이크한 게임(`config::kShippingGameName`).
     *          게임 이름을 엔진 TU 에 베이크하지 않으므로 Dev 에서 활성 게임을 바꿔도 엔진이 다시 컴파일되지 않습니다.
     * @note `select` 는 기동 스레드에서 한 번, 모듈 · 설정을 읽기 전에 부릅니다(코어 범위의 `CrashHandlerSubsystem`). 고르기 전에 묻는 쪽(테스트)은 기본 게임을 받습니다.
     */
    class SW_API GameSelection
    {
    public:
        /** @brief 빌드의 게임을 적어 둡니다. 활성 게임 파일이 없거나 이름이 `isValidName` 이 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool select();

        /** @brief 고른 게임 이름입니다. 고르기 전이면 기본 게임(Dev: 빌드의 활성 게임, Shipping: 베이크한 게임)이고, 그것도 없거나 틀리면 멈춥니다(빈 이름을 돌려주지 않는다). */
        static string getName();
        /** @brief 게임 이름으로 쓸 수 있으면 true 입니다 — 비지 않고 `kNameCapacity` 보다 짧으며 영문자 · 숫자 · `_` · `-` 만 든다(경로 조각이 되므로 `/` · `..` 를 막는다). */
        [[nodiscard]] static bool isValidName( string_view name );
        /** @brief 고른 게임의 프리셋 경로(`Config/Game/<이름>.json`)입니다. */
        static string getConfigPath();
        /** @brief 고른 게임의 전용 서버 운영 설정 경로(`Config/Server/<이름>.json`)입니다. 파일이 없을 수 있다(서버가 없는 게임). */
        static string getServerConfigPath();
        /** @brief 게임 이름의 최대 길이(끝 0 포함)입니다. */
        static constexpr uint32 kNameCapacity = 64;

    private:
        /** @brief 고른 이름을 적어 둡니다(`select` 가 기동 스레드에서 한 번). */
        static void storeName( string_view name );
        /** @brief @p folder 아래 `<게임 이름>.json` 경로입니다(프리셋 · 서버 설정이 함께 쓴다). */
        static string makePresetPath( string_view folder );
    };
} // namespace sw
