/**
 * @file KlondikeGame.h
 * @brief 솔리테어(클론다이크)를 구현합니다. 7열, 파운데이션 4개, 스톡, 웨이스트를 두고 옮기기 규칙 검사, 1장 또는 3장 뽑기, 자동 완료, 되돌리기를 지원합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /**
     * @brief 규칙 설정입니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `KlondikeGame::initialize*` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API KlondikeRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 1, Max = 3 )
        int32 _drawCount{ 1 }; ///< 스톡에서 한 번에 뒤집는 장수이다(규칙은 1 또는 3)
        /** @brief `_maxRecycle` 가 이 값이면 되돌리기 횟수에 제한이 없다. */
        static constexpr int32 kUnlimitedRecycle = -1;

        PROPERTY( Min = -1 )
        int32 _maxRecycle{ kUnlimitedRecycle }; ///< 웨이스트를 스톡으로 되돌릴 수 있는 횟수이다(`kUnlimitedRecycle` 이면 제한이 없다)

        /** @brief @p recycleCount 번 되돌린 뒤 한 번 더 되돌릴 수 있는지입니다. */
        bool canRecycle( int32 recycleCount ) const { return _maxRecycle == kUnlimitedRecycle || recycleCount < _maxRecycle; }
        /** @brief 되돌린 수 @p recycleCount 가 이 규칙에서 있을 수 있는 값인지입니다(저장 검사). */
        bool isRecycleCountValid( int32 recycleCount ) const { return 0 <= recycleCount && ( _maxRecycle == kUnlimitedRecycle || recycleCount <= _maxRecycle ); }
    };
} // namespace sw

namespace sw
{
    /** @brief 판 전체의 상태입니다. 되돌리기는 이 상태를 통째로 쌓아 둡니다(52장이라 작습니다). */
    struct KlondikeState
    {
        static constexpr int32 kColumnCount     = 7;
        static constexpr int32 kFoundationCount = 4;

        CardPile _arrTableau[kColumnCount]{};
        int32    _arrFaceDownCount[kColumnCount]{};  ///< 열마다 아래에서부터 뒤집혀 있는 장수이다
        CardPile _arrFoundation[kFoundationCount]{}; ///< index 가 무늬(StandardSuit)이다
        CardPile _stock{};
        CardPile _waste{};
        int32    _recycleCount{ 0 };
        int32    _moveCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class KlondikeGame
     * @brief 클론다이크 한 판을 진행합니다. 옮기기는 모두 규칙을 검사하고, 어긋나면 false 를 반환하며 아무것도 바꾸지 않습니다.
     * @details 테이블에는 색이 번갈아 가며 하나씩 내려가야 하고, 빈 열에는 킹만 놓을 수 있다. 파운데이션은 무늬별로 에이스부터 하나씩 올라간다.
     *          열에서 패를 옮겨 뒤집힌 패가 맨 위가 되면 저절로 뒤집는다(되돌리기도 그것까지 되돌린다).
     */
    class SW_KIT_API KlondikeGame
    {
    public:
        KlondikeGame();

        /** @brief 섞은 덱으로 새 판을 엽니다. 설정이 범위 밖이면 오류를 남기고 false 를 반환하며 판은 그대로입니다. 아래 두 함수도 같습니다. */
        [[nodiscard]] bool initialize( const KlondikeRules& settings, uint32 seed );
        /** @brief 주어진 덱(맨 위부터)을 한 줄씩 나눕니다. 열 c 에 c + 1 장을 놓고 맨 위만 앞면으로 하며, 나머지는 스톡이 됩니다. */
        [[nodiscard]] bool initializeWithDeck( const KlondikeRules& settings, const CardPile& deck );
        /** @brief 판 상태를 그대로 설정합니다(테스트와 이어 하기용). */
        [[nodiscard]] bool initializeFromState( const KlondikeRules& settings, const KlondikeState& state );

        /** @brief 스톡에서 뒤집습니다. 스톡이 비었으면 웨이스트를 스톡으로 되돌립니다. 둘 다 비었거나 되돌리기 횟수를 다 썼으면 false 를 반환합니다. */
        [[nodiscard]] bool drawStock();
        [[nodiscard]] bool moveWasteToTableau( int32 column );
        [[nodiscard]] bool moveWasteToFoundation();
        [[nodiscard]] bool moveTableauToFoundation( int32 column );
        /** @brief 열 @p fromColumn 의 맨 위 @p count 장(앞면이어야 합니다)을 @p toColumn 위로 옮깁니다. */
        [[nodiscard]] bool moveTableauToTableau( int32 fromColumn, int32 count, int32 toColumn );
        [[nodiscard]] bool moveFoundationToTableau( int32 suit, int32 column );
        /** @brief 마지막 옮기기를 되돌립니다. 되돌릴 것이 없으면 false 를 반환합니다. */
        [[nodiscard]] bool undo();

        /** @brief @p card 를 @p column 위에 놓을 수 있는지 반환합니다. 색이 번갈아야 하고 숫자가 하나 낮아야 하며, 빈 열에는 킹만 놓을 수 있습니다. */
        static bool canStackOnTableau( const Card& card, const CardPile& column );
        bool        canPlaceOnFoundation( const Card& card ) const;
        bool        isWon() const;
        /** @brief 파운데이션 넷에 올라간 카드의 합입니다(0..52). */
        int32 getFoundationCardCount() const;
        /** @brief 스톡과 웨이스트가 비었고 뒤집힌 패도 없어서, 파운데이션으로만 올려도 끝나는지 반환합니다. */
        bool canAutoComplete() const;
        /** @brief 자동 완료입니다. 올릴 수 있는 패를 파운데이션으로 올리며, 되돌리기 한 번으로 묶습니다. 올린 장수를 반환합니다. */
        int32 autoComplete();

        /**
         * @brief 판(열, 뒤집힌 장수, 파운데이션, 스톡, 웨이스트, 되돌린 수, 옮긴 수)과 되돌리기 기록을 씁니다. 설정은 `initialize` 에서 받으므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 규칙으로 나올 수 없는 판(트럼프에 없거나 겹친 카드, 순서가 틀린 파운데이션, 뒤집힌 맨 위, 범위 밖 수)이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        const KlondikeState& getState() const { return _state; }
        const KlondikeRules& getSettings() const { return _settings; }
        int32                getUndoCount() const { return static_cast<int32>( _listHistory.size() ); }
        /** @brief 판이 바뀔 때마다 오르는 번호입니다(옮기기 · 뽑기 · 되돌리기 · 새 판 · 읽기). 같은 번호면 판이 같아 HUD 글을 다시 짜지 않아도 됩니다. 저장하지 않습니다. */
        uint32 getRevision() const { return _revision; }

    private:
        bool isColumnValid( int32 column ) const;
        void pushHistory();
        void revealColumnTop( int32 column );
        void moveToFoundation( const Card& card );

    private:
        vector<KlondikeState> _listHistory;
        KlondikeState         _state;
        KlondikeRules         _settings;
        uint32                _revision;
    };
} // namespace sw
