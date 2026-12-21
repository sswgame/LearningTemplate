/**
 * @file IMinigameResultSource.h
 * @brief 미니게임이 끝날 때 바탕 판으로 넘길 결과 값을 내는 리플렉션 인터페이스입니다.
 * @details 결과를 받는 쪽(허브의 보상 표)과 모으는 쪽(`MinigameSubsystem`)이 아는 계약이라 디렉터 기반(`GameModeComponent`)에 두지 않는다 —
 *          언리얼 `AGameMode` 도 허브 같은 상위 흐름의 결과 규약을 기반에 들지 않는다. 판 끝이 있는 디렉터는 `MatchGameModeComponent` 가 포트로 내보내고,
 *          끝이 없는 판(마을 · 도시 · 공원)의 디렉터는 저마다 내보낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MinigameResultValue;

    /**
     * @class IMinigameResultSource
     * @brief 한 판 임시 상태(미니게임 지갑 · 창고 · 점수)를 결과 값 목록으로 내는 계약입니다(`REFLECT_INTERFACE( IMinigameResultSource, _minigameResultPort )`).
     * @details 찾기는 `ComponentRegistry::getAllInterfaces<IMinigameResultSource>()` 다(`MinigameSubsystem::collectDirectorResults`). 같은 이름의 값은 목록에 따로 실려 받는 쪽이 더한다.
     */
    REFLECT( Interface, Category = "Minigame", DisplayName = "Minigame Result Source", Tooltip = "Contract of the component that reports the values a minigame hands back to its base world" )
    struct SW_GAME_API IMinigameResultSource
    {
        REFLECT_BODY();

        virtual ~IMinigameResultSource() = default;

        /** @brief 지금까지 번 결과 값을 @p outListValue 뒤에 더합니다(비우지 않는다). */
        virtual void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const = 0;
    };

    struct MinigameResultPortAccessTag;

    /** @brief `MinigameResultPort` 가 주인의 private 포트 멤버 · `collectMinigameResult` 에 닿는 통로입니다(`REFLECT_BODY()` 가 `ReflectAccess` 를 친구로 연다). */
    template <>
    struct ReflectAccess<MinigameResultPortAccessTag>
    {
        template <typename TOwner>
        static void collectOwnerResult( const IMinigameResultSource& port, vector<MinigameResultValue>& outListValue )
        {
            getPortOwner<const TOwner>( port, offsetof( TOwner, _minigameResultPort ) ).collectMinigameResult( outListValue );
        }
    };

    /**
     * @brief 주인 @p TOwner 의 `collectMinigameResult` 로 결과 계약을 넘기는 포트입니다. 주인은 `REFLECT_INTERFACE( IMinigameResultSource, _minigameResultPort )` 와
     *        `MinigameResultPort<TOwner> _minigameResultPort;` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct MinigameResultPort final : IMinigameResultSource
    {
        void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const override
        {
            ReflectAccess<MinigameResultPortAccessTag>::collectOwnerResult<TOwner>( *this, outListValue );
        }
    };
} // namespace sw
