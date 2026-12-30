/**
 * @file MoveFrameData.h
 * @brief 기술 하나의 프레임 데이터와 그 진행을 정의합니다.
 * @details 기술 하나의 발생, 지속, 후딜, 피해와 경직, 공격 높이, 판정 플래그, 캔슬 창, 프레임별 히트박스, 소리(시작, 맞음, 막힘)를 표로 적고, 그 표를 타임라인으로 진행한다.
 *          철권, 캡슐파이터, 소울라이크, 위쳐, 젤다의 근접 공격이 같은 표를 쓴다.
 *          시간 단위가 정수 프레임이라 결정적이며, 게임은 `FixedStepTimer` 로 고정 걸음마다 `advanceFrame` 을 부른다.
 *
 *          프레임 번호는 1 부터 센다. `_startup` 은 첫 지속(active) 프레임의 번호이다(철권의 "i10" 은 10 프레임째에 맞는다).
 *          그래서 발생 구간은 1 .. startup-1, 지속 구간은 startup .. startup+active-1, 후딜은 그다음 recovery 프레임이다.
 *          전체 길이는 startup - 1 + active + recovery 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/HitStopClock.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StateIO;
    class ValidationContext;
    class XMLNode;

    /** @brief 공격 높이입니다. 철권의 상단, 중단, 하단, 잡기에 해당합니다. */
    ENUM()
    enum class AttackHeight : uint8
    {
        High = 0,
        Mid,
        Low,
        Throw,
    };

    /** @brief 히트박스의 모양입니다. */
    ENUM()
    enum class HitboxShape : uint8
    {
        Box = 0, ///< 중심 (x, y), 크기 (w, h)
        Capsule, ///< 중심 (x, y), 크기 (w, h) 의 끝이 둥근 상자. 반지름은 min(w, h) / 2 다
    };

    /** @brief 프레임 구간 하나의 히트박스입니다. 좌표는 기술을 쓰는 쪽 기준(x 가 앞, y 가 위)이고, 단위는 게임이 정합니다. */
    REFLECT()
    struct SW_GAME_API MoveHitbox
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY( Name = "w", Min = 0.0 )
        float32 _width{ 0.0f };
        PROPERTY( Name = "h", Min = 0.0 )
        float32 _height{ 0.0f };
        PROPERTY( Name = "from", Min = 1 )
        int32 _fromFrame{ 0 }; ///< 이 프레임부터(포함). 0 은 적지 않은 것이고 읽은 뒤 기술의 첫 지속 프레임이 된다(`resolveFrameRanges`)
        PROPERTY( Name = "to", Min = "_fromFrame" )
        int32 _toFrame{ 0 }; ///< 이 프레임까지(포함). 0 은 적지 않은 것이고 마지막 지속 프레임이 된다
        PROPERTY()
        HitboxShape _shape{ HitboxShape::Box };
    };

    struct MoveFrameData;

    /**
     * @brief 캔슬 창 하나입니다. 이 프레임 구간에 이어 낼 수 있는 기술을 이름이나 묶음으로 담습니다(둘 중 하나는 적는다).
     * @details 묶음으로 적으면 그 묶음의 기술을 더할 때 창을 고치지 않는다(스트리트 파이터의 "필살기 캔슬 가능"). 기술에 없는 묶음 이름은 참조 표(`data_catalog_references.xml`)가 오류로 알린다.
     */
    REFLECT()
    struct SW_GAME_API MoveCancelWindow
    {
        REFLECT_BODY();

        PROPERTY( Name = "moves" )
        vector<hashed_string> _listMoveID{};
        PROPERTY( Name = "groups" )
        vector<hashed_string> _listGroup{}; ///< 이어 낼 수 있는 기술 묶음(`MoveFrameData::_group`)
        PROPERTY( Name = "from", Min = 1 )
        int32 _fromFrame{ 0 }; ///< 0 은 적지 않은 것이고 읽은 뒤 지속 구간의 다음 프레임이 된다(`MoveFrameData::resolveFrameRanges`)
        PROPERTY( Name = "to", Min = "_fromFrame" )
        int32 _toFrame{ 0 }; ///< 0 은 적지 않은 것이고 기술의 마지막 프레임이 된다
        PROPERTY( Name = "onHit" )
        uint8 _bOnHitOnly : 1; ///< 맞거나 막혔을 때만 캔슬할 수 있다. 헛치면 캔슬할 수 없다(철권과 스트리트 파이터의 일반기 캔슬)

        MoveCancelWindow();

        /** @brief 이 창이 기술 @p move 로 이어지는지 반환합니다. 프레임 구간과 닿음은 보지 않습니다. */
        bool canCancelInto( const MoveFrameData& move ) const;
    };

    /** @brief 기술 하나의 프레임 데이터입니다. 프레임 수는 모두 정수, 피해는 게임이 정한 단위입니다. */
    REFLECT()
    struct SW_GAME_API MoveFrameData
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY()
        hashed_string _group{}; ///< 캔슬 창이 함께 가리키는 기술 묶음(보통기 · 필살기 · EX, 이름은 데이터가 정한다). 비면 묶음으로는 이어지지 않는다
        PROPERTY( XMLForm = Repeated, Name = "Hitbox" )
        vector<MoveHitbox> _listHitbox{};
        PROPERTY( XMLForm = Repeated, Name = "Cancel" )
        vector<MoveCancelWindow> _listCancel{};
        PROPERTY()
        hashed_string _startSound{}; ///< 기술을 낼 때의 사운드 이벤트(`*.audioevents.xml`). 비면 소리가 없다(아래도). 판의 알림을 받는 디렉터가 낸다 — 진행(`MoveTimeline`)은 롤백이 다시 돌려 소리를 쌓지 않는다
        PROPERTY()
        hashed_string _hitSound{}; ///< 맞혔을 때(잡기면 던졌을 때)
        PROPERTY()
        hashed_string _blockSound{}; ///< 가드에 막혔을 때
        PROPERTY()
        float32 _damage{ 0.0f };
        PROPERTY( Name = "chip", Min = 0.0 )
        float32 _chipDamage{ 0.0f }; ///< 가드 피해(막혀도 깎이는 양)
        PROPERTY( Min = 1 )
        int32 _startup{ 1 }; ///< 첫 지속 프레임 번호(1 이상)
        PROPERTY( Min = 1 )
        int32 _active{ 1 };
        PROPERTY( Min = 0 )
        int32 _recovery{ 0 };
        PROPERTY( Min = 0 )
        int32 _hitstun{ 0 }; ///< 맞은 쪽이 못 움직이는 프레임(맞은 프레임 다음부터)
        PROPERTY( Min = 0 )
        int32 _blockstun{ 0 }; ///< 막은 쪽이 못 움직이는 프레임
        PROPERTY( Min = 0 )
        int32 _hitstop{ 0 }; ///< 닿은 순간 양쪽이 멈추는 프레임(타격감). 이득 계산에는 넣지 않는다
        PROPERTY()
        AttackHeight _height{ AttackHeight::Mid };
        PROPERTY()
        uint8 _bLauncher : 1; ///< 띄운다(콤보 시동)
        PROPERTY()
        uint8 _bKnockdown : 1; ///< 눕힌다
        PROPERTY()
        uint8 _bWallSplat : 1; ///< 벽에 붙인다
        PROPERTY()
        uint8 _bUnblockable : 1; ///< 가드 불가(높이로 피하는 것은 된다)

        MoveFrameData();

        /** @brief 전체 길이(프레임)입니다. startup - 1 + active + recovery 와 같습니다. */
        int32 getTotalFrames() const { return _startup - 1 + _active + _recovery; }
        /** @brief 마지막 지속 프레임 번호입니다. */
        int32 getLastActiveFrame() const { return _startup + _active - 1; }
        /** @brief 읽은 뒤 적지 않은 이름을 id 로, 적지 않은 히트박스 · 캔슬 창의 구간을 이 기술의 프레임으로 채우고 빈 구간을 봅니다. 기술을 읽는 곳은 모두 부릅니다. */
        [[nodiscard]] bool resolveFrameRanges( ValidationContext& context );
    };

    /** @brief 커맨드 기술이 나갈 때 하는 일입니다. */
    ENUM()
    enum class CommandMoveEffect : uint8
    {
        Attack = 0, ///< 공격한다
        Awaken,     ///< 각성 상태를 연다
        SwapWeapon, ///< 다음 무기로 바꾼다(후딜 중이면 무기 교체 캔슬 — 던전앤파이터 · 건즈)
    };

    /**
     * @brief `MoveCatalog` 의 `<Move>` 한 줄입니다. 프레임 데이터(물려받은 칸)에 커맨드와 효과를 더합니다.
     * @details `command` 를 적은 기술이 커맨드 기술이고 `CommandMoveRunner` 가 낸다. 안 적은 기술은 콤보나 게임이 id 로 낸다. 그래서 기술 하나는 한 줄이다(`FighterMove` 와 같다).
     */
    REFLECT()
    struct SW_GAME_API CommandMoveDef : public MoveFrameData
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Command notation such as 1, f,f+1 or 1+2 (InputCommandParser)" )
        string _command{};
        PROPERTY( Min = 0.0, Tooltip = "Damage multiplier over the basic attack" )
        float32 _damageScale{ 1.0f };
        PROPERTY( Tooltip = "What the move does when it becomes active" )
        CommandMoveEffect _effect{ CommandMoveEffect::Attack };
    };

    /**
     * @brief 콤보 하나입니다. 같은 `MoveCatalog` 의 기술 id 를 순서대로 연결하며, 다음 기술로 가려면 그 기술의 캔슬 창이 열려 있어야 합니다. 앞 기술의 창이 다음 기술을 가리키지 않는 콤보는 읽을 때 오류입니다.
     * @details 키트마다 콤보 형식을 따로 두지 않는다. 액션 플랫포머의 무기 콤보와 메카의 근접 콤보가 이 표를 읽는다.
     */
    REFLECT()
    struct SW_GAME_API MoveComboDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "moves" )
        vector<hashed_string> _listMove{}; ///< 속성 `moves`(하나 이상, 모두 이 카탈로그의 기술)
        PROPERTY( Name = "buffer", Min = 0 )
        int32 _attackBufferFrames{ 8 }; ///< 공격 버튼을 이 프레임 수만큼 기억한다(콤보를 미리 누를 수 있다)
        PROPERTY( Name = "switchMove" )
        hashed_string _switchMove{}; ///< 기술 중 이 콤보로 전환할 때 내는 진입 공격. 비면 쉬는 중에만 전환한다
        PROPERTY( Name = "switchCooldown", Min = 0 )
        int32 _switchCooldownFrames{ 0 }; ///< 이 콤보로 전환한 뒤 다시 전환하지 못하는 프레임 수
    };

    /**
     * @class MoveCatalog
     * @brief 기술의 프레임 데이터와 콤보 표(`<MoveCatalog>`)를 읽습니다.
     * @code
     *     <MoveCatalog><Move id=".." group="Normal" startSound=".." hitSound=".." blockSound=".." startup="10" active="2" recovery="15" damage="12" chip="2" hitstun="20" blockstun="12" hitstop="8"
     *         height="Mid" launcher="false" knockdown="false" wallSplat="false" unblockable="false" command="f,f+1" damageScale="2" effect="Attack">
     *         <Hitbox from="10" to="11" x=".." y=".." w=".." h=".." shape="Box"/><Cancel from="12" to="20" moves="a,b" groups="EX" onHit="true"/></Move>
     *         <Combo id="sword" moves="a,b" buffer="8" switchMove="a" switchCooldown="30"/></MoveCatalog>
     * @endcode
     */
    class SW_GAME_API MoveCatalog : public GameCatalog<CommandMoveDef, XMLCatalog<MoveCatalog>>
    {
        friend class XMLCatalog<MoveCatalog>;

    public:
        // 원소 이름이다(`loadRoot · FighterCatalog` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kMoveElement = "Move";

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<MoveCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".moves.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `MoveFrameData.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "MoveCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        MoveCatalog();

        /** @brief 콤보입니다. 없으면 nullptr 입니다. 있는 콤보의 기술은 모두 이 카탈로그에 있습니다(읽을 때 봅니다). */
        const MoveComboDef* findCombo( const hashed_string& id ) const { return _comboCatalog.find( id ); }

    private:
        static constexpr const utf8* kXMLRootName = "MoveCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadMove( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadCombo( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<MoveComboDef> _comboCatalog;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<MoveCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, MoveCatalog );

    /** @brief 기술이 진행되는 위상입니다. */
    ENUM()
    enum class MovePhase : uint8
    {
        Idle = 0, ///< 기술을 쓰지 않는다
        Startup,
        Active,
        Recovery,
        Finished, ///< 마지막 프레임이 지났다(다음 기술 · 중립으로)
    };

    /**
     * @class MoveTimeline
     * @brief 기술 하나를 프레임 단위로 진행합니다.
     * @details 위상, 지금 켜진 히트박스, 캔슬 가능 여부, 프레임 이득, 히트스톱을 관리한다.
     *          기술 정의는 복사해 보관하므로 카탈로그가 바뀌어도 진행 중인 기술은 그대로이다.
     *          히트스톱이 남아 있으면 `advanceFrame` 은 프레임을 넘기지 않고 히트스톱만 줄인다.
     *          맞은 쪽도 같은 수만큼 멈추므로 히트스톱은 프레임 이득에 들지 않는다.
     *          진행 상태(프레임, 히트스톱, 재생, 닿음, 막힘)는 리플렉션 프로퍼티라서 롤백 키트가 스키마 결합형(`LayoutSerializer`)으로 싣는다.
     *          기술 정의(`_move`)는 카탈로그의 것이라 싣지 않는다. 읽은 쪽이 기술을 찾아 `restoreState` 로 다시 붙인다.
     */
    REFLECT()
    class SW_GAME_API MoveTimeline
    {
    public:
        REFLECT_BODY();
        MoveTimeline();

        /**
         * @brief 기술을 시작합니다. 지금 프레임은 1 이며, 첫 프레임이 화면에 나온 상태입니다.
         * @details 시작 · 지속 프레임이 1 미만이거나 후딜이 음수이면 오류를 남기고 false 입니다(올려 맞추지 않습니다).
         */
        [[nodiscard]] bool start( const MoveFrameData& move );
        /** @brief 기술을 버리고 중립으로 돌아갑니다. 맞아서 끊길 때 씁니다. */
        void cancel();
        /**
         * @brief 상태를 바로 넣습니다. 롤백과 리플레이 복원에 씁니다.
         * @details @p frame 은 1 부터 기술 전체 길이까지, @p hitstopRemaining 은 0 이상이어야 한다.
         *          기술 자체(`MoveFrameData`)는 바이트에 싣지 않고, 쓰는 쪽이 id 로 다시 찾아 넘긴다. 상태는 프레임, 히트스톱, 닿음뿐이다.
         * @return 범위를 벗어나면 false 이고 타임라인은 그대로입니다.
         */
        [[nodiscard]] bool restoreState( const MoveFrameData& move, int32 frame, int32 hitstopRemaining, bool bContact, bool bBlocked );
        /**
         * @brief 한 프레임 진행합니다. 히트스톱 중이면 히트스톱만 하나 줄이고 false 입니다.
         * @return 프레임이 실제로 넘어갔으면 true 입니다.
         */
        bool advanceFrame();
        /** @brief 닿았음을 표시하고 기술의 `_hitstop` 만큼 멈춥니다. `_bOnHitOnly` 캔슬 창이 열립니다. @p bBlocked 는 가드에 막혔는지 나타냅니다. */
        void registerContact( bool bBlocked );

        MovePhase getPhase() const;
        /** @brief 지금 프레임 번호(1 부터, 시작 전 0)입니다. */
        int32                getFrame() const { return _frame; }
        const MoveFrameData& getMove() const { return _move; }
        bool                 isPlaying() const { return _bPlaying == SW_TRUE; }
        bool                 hasContact() const { return _bContact == SW_TRUE; }
        bool                 wasBlocked() const { return _bBlocked == SW_TRUE; }
        bool                 isInHitStop() const { return _hitStop.isActive(); }
        /** @brief 이 기술의 멈춤 시계입니다. */
        const HitStopClock& getHitStop() const { return _hitStop; }
        /** @brief 지금 프레임에 켜진 히트박스를 @p outListHitbox 에 채우고(먼저 비웁니다) 그 개수를 반환합니다. */
        uint32 collectActiveHitboxes( vector<MoveHitbox>& outListHitbox ) const;
        /** @brief 지금 프레임에 @p move 로 캔슬할 수 있으면 true 입니다. */
        bool canCancelInto( const MoveFrameData& move ) const;
        /**
         * @brief 지금 프레임에 닿았다고 보고 계산한 프레임 이득입니다.
         * @details 이득은 (막혔으면 blockstun, 아니면 hitstun) - (남은 지속 프레임 + 후딜)이며,
         *          stun - (전체 길이 - 지금 프레임)과 같다.
         *          지금 프레임이 닿은 프레임이고, 맞은 쪽의 경직은 그다음 프레임부터 센다.
         *          양수면 공격 쪽이 먼저 움직인다(+ 이득). 음수면 막힌 뒤 반격당할 수 있는 프레임 수이며, 철권에서 -10 이하는 확정 반격이다.
         *          히트스톱은 양쪽이 같이 멈추므로 계산에서 빠진다.
         */
        int32 computeFrameAdvantage( bool bOnBlock ) const;

        /**
         * @brief 재생 중이면 기술 id, 프레임, 히트스톱, 접촉, 막힘을 쓰고 읽습니다. 기술 정의는 카탈로그의 것이므로 id 만 싣습니다.
         * @details 읽을 때는 @p pCatalog 가 필수이고 쓸 때는 쓰지 않습니다. 바이트가 깨졌거나 없는 기술이면 `io` 가 실패하고 상태는 그대로입니다.
         */
        void serializeState( StateIO& io, const MoveCatalog* pCatalog );

    private:
        MoveFrameData _move;
        PROPERTY( Min = 0 )
        int32 _frame{ 0 };
        PROPERTY()
        HitStopClock _hitStop{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bPlaying{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bContact{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBlocked{ SW_FALSE };
    };
} // namespace sw
