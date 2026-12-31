/**
 * @file GameModeTestComponent.h
 * @brief 디렉터 열기 테스트(`TestGameModeComponent.cpp`)가 다는 디렉터입니다 — 개발 구성만 코드젠하고 "Add Component" 메뉴에 나오지 않는다.
 * @details 앞 판의 값을 되돌리지 않는 모양(더하기만, 조건이 맞을 때만 적기)으로 일부러 적는다 — 되돌림은 기반(`GameModeComponent::resetAndStartGame`)이 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 판을 열 때 라운드를 하나 더하고, `_bWins` 면 우승자 · 점수 · 보너스를 적는 디렉터입니다.
     * @details `_catalogPath` 를 적으면 콘텐츠 규칙 표를 받아, 키트 규칙 객체처럼 날 포인터(`_pBound`)와 항목(`_pEntry`)을 빌린다 — 읽기가 다시 묶는다.
     */
    REFLECT( HideInMenu )
    struct GameModeTestComponent : public GameModeComponent
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _roundCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _winner{ -1 }; ///< 우승자 번호(-1 없음)
        PROPERTY( RuntimeState )
        vector<int32>                     _listScore{};
        int32                             _handValue; ///< 손 본문이 멤버에 바로 읽는 값 — 음수는 읽은 뒤 거절한다
        string                            _catalogPath;
        BoundAssetRef<ContentRuleCatalog> _pCatalog;
        const ContentRuleCatalog*         _pBound; ///< 규칙 객체가 빌린 판
        const ContentRuleDef*             _pEntry; ///< 규칙 객체가 빌린 항목
        uint32                            _restoredCount;
        uint32                            _refusedCount;
        uint32                            _viewCount;       ///< 모습을 다시 세울 때 세우는 수. 시작에는 한 조각에 하나다
        uint32                            _openedViewCount; ///< 지금까지 세운 수
        PROPERTY( RuntimeState )
        uint8                  _bBonus          : 1;
        uint8                  _bWins           : 1; ///< 다음 판이 우승자를 적는다 — 상태 칸이 아니라 되돌리지 않는다
        uint8                  _bResetOnRestore : 1; ///< 복원 뒤 다시 세우기가 실린 칸(`_roundCount`)을 덮는다(검사가 잡는 결함 모양)
        [[maybe_unused]] uint8 _reserved        : 5;

        explicit GameModeTestComponent( GameObject& owner )
            : GameModeComponent{ owner }
            , _handValue{ 0 }
            , _catalogPath{}
            , _pCatalog{}
            , _pBound{ nullptr }
            , _pEntry{ nullptr }
            , _restoredCount{ 0 }
            , _refusedCount{ 0 }
            , _viewCount{ 0 }
            , _openedViewCount{ 0 }
            , _bBonus{ SW_FALSE }
            , _bWins{ SW_TRUE }
            , _bResetOnRestore{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 판을 열 때 부르는 플레이어 상태 찾기입니다. */
        const GameObject* requirePlayerStateForTest() const { return requirePlayerState(); }
        /** @brief 걸음 밖에서 모습이 바뀌었음을 알립니다(명령이 배치를 바꾼 디렉터의 자리). */
        void markViewChangedForTest() { markViewChanged(); }

    protected:
        bool startGame() override
        {
            if ( _catalogPath.empty() == false )
            {
                if ( loadRequired( _catalogPath, _pCatalog ) == false )
                    return false;
                _pBound = _pCatalog.get();
                _pEntry = _pBound->find( hashed_string( "marine" ) );
            }
            ++_roundCount;
            if ( _bWins == SW_TRUE )
            {
                _winner = 1;
                _bBonus = SW_TRUE;
                _listScore.push_back( 10 );
            }
            return true;
        }
        void onFlush( GameObjectManager& manager, bool bRespawnViews ) override
        {
            if ( bRespawnViews == false )
                return;
            _openedViewCount = 0;
            while ( isOpening() == false && continueOpening( manager ) == false )
            {
            }
        }
        [[nodiscard]] bool continueOpening( GameObjectManager& /*manager*/ ) override
        {
            if ( _openedViewCount < _viewCount )
                ++_openedViewCount;
            return _openedViewCount == _viewCount;
        }
        void serializeGameState( StateIO& io ) override
        {
            io.header( StateFormatDesc{ "TGMC" } );
            io.value( _handValue );
            io.validate( _handValue >= 0 );
            io.end();
            const bool bReadOk = io.isWriting() == false && io.isOk();
            if ( bReadOk == false || _catalogPath.empty() )
                return;
            const ContentRuleDef* const pEntry = _pCatalog->find( hashed_string( "marine" ) );
            if ( io.validate( pEntry != nullptr ) == false )
                return;
            _pBound = _pCatalog.get();
            _pEntry = pEntry;
        }
        void onStateRestored( bool bRestored ) override
        {
            ++( bRestored ? _restoredCount : _refusedCount );
            if ( _bResetOnRestore == SW_TRUE )
                _roundCount = 0;
        }
        void updateGame( GameSeconds frameTime ) override { (void)frameTime; }
    };

    /**
     * @brief 판 디렉터 베이스(`MatchGameModeComponent`)의 몫을 테스트하는 디렉터입니다 — 걸음마다 자동 플레이의 수를 세고, 테스트가 판을 끝낸다.
     * @details 결과를 보이는 시간은 베이스 기본값이라 테스트가 그 시간을 흘리지 않으면 미니게임을 끝내러 가지 않는다(미니게임 흐름 없는 테스트 세계).
     */
    REFLECT( HideInMenu )
    struct MatchGameModeTestComponent : public MatchGameModeComponent
    {
        REFLECT_BODY();

        uint32 _autoPlayStepCount; ///< `consumeAutoPlayStep` 이 참이던 걸음 수

        explicit MatchGameModeTestComponent( GameObject& owner )
            : MatchGameModeComponent{ owner }
            , _autoPlayStepCount{ 0 }
        {
        }

        void finishMatchForTest( MatchResult result ) { finishMatch( result ); }

    protected:
        bool startGame() override { return true; }
        void serializeGameState( StateIO& io ) override
        {
            io.header( StateFormatDesc{ "TMGM" } );
            io.end();
        }
        void updateMatch( GameSeconds frameTime ) override
        {
            if ( consumeAutoPlayStep( frameTime ) )
                ++_autoPlayStepCount;
        }
    };
} // namespace sw
