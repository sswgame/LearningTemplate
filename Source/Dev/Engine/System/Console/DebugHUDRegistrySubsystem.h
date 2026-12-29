/**
 * @file DebugHUDRegistrySubsystem.h
 * @brief 디버그 HUD 섹션 레지스트리와 `SW_DEBUG_HUD_SECTION` · `SW_DEBUG_HUD_CATEGORY` 입니다. EngineDev 에 있어 배포 구성에는 없습니다.
 * @details 섹션 하나가 디버그 범주 하나다(언리얼 Gameplay Debugger 의 카테고리) — HUD 줄 · 월드에 그리는 도형 · 감시 값 묶음 · 비주얼 로거 분류가 같은 이름 아래 같은 스위치(`hud <이름> on`)로 켜진다.
 *          언리얼 Gameplay Debugger 가 `WITH_GAMEPLAY_DEBUGGER` 로 배포에서 빠지는 자리다. 여기는 런타임 소스가 include 하면 타깃 가드가 멈춘다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Registry/StaticAutoRegister.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Module/ModuleEntryAutoRegister.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IDebugDrawQueue;
    class Scene;
    class SceneIterationKey;

    /** @brief HUD 줄 값의 색 갈래입니다. 상태만 색을 갖는다 — 보통 값은 중립이고 실패 · 경고만 경고색이다(앱 화면 규칙: 강조색은 데이터 · 상태에만). */
    ENUM()
    enum class DebugHUDLineStyle : uint8
    {
        Neutral,
        Warning,
    };

    /** @brief HUD 섹션 한 줄입니다(이름 · 값 · 값의 색 갈래). */
    struct DebugHUDLine
    {
        string            _label;
        string            _value;
        DebugHUDLineStyle _style{ DebugHUDLineStyle::Neutral };
        GameObjectHandle  _object{}; ///< 줄이 가리키는 오브젝트(목록에서 눌러 대상으로 지정한다, 없으면 무효)
    };

    /**
     * @class DebugHUDSectionWriter
     * @brief 섹션 본문이 줄과 그래프를 적는 곳입니다. HUD 가 갱신할 때마다(켜진 섹션만) 비우고 본문에 넘깁니다.
     * @details 줄 칸은 지우지 않고 다시 써서, 줄 수가 그대로면 문자열 용량을 다시 쓴다. 게임 스레드에서만 씁니다.
     */
    class SW_DEV_ENGINE_API DebugHUDSectionWriter
    {
    public:
        /** @brief HUD 틀(레지스트리 · HUD · 에디터 HUD 뷰 · 테스트)만 만든다 — 열쇠를 받아 섹션 본문에 넘긴다(`getSceneIterationKey`). */
        explicit DebugHUDSectionWriter( const SceneIterationKey& key );

        /** @brief 줄 · 그래프 · 줄 상한을 비웁니다(칸과 `showAllLines` 는 남긴다). */
        void reset();
        /**
         * @brief 줄과 항목을 자르지 않습니다. 스크롤 · 정렬 · 거르기를 하는 곳(Debug Stats 창 · `hud.print` · `hud.sort` · `hud.csv`)이 켭니다.
         * @details 섹션 본문에서 잘라 두면 창의 거르기 · 정렬이 잘린 목록만 본다. 화면이 고정된 HUD 만 상한을 쓴다(언리얼 Stats 창은 전부 보인다).
         */
        void showAllLines() { _bShowAllLines = SW_TRUE; }
        /** @brief 항목 @p count 개 가운데 적을 수입니다. HUD 면 @p hudLimit 까지, `showAllLines` 면 모두입니다. */
        size_t getShownCount( size_t count, size_t hudLimit ) const { return _bShowAllLines != SW_FALSE || count < hudLimit ? count : hudLimit; }
        /** @brief 바이트를 HUD 줄의 단위 MB 로 바꿉니다. 단위를 고정한다 — 예산(`hud.budget`)이 값 앞의 수를 읽는다(`StringUtil::formatByteSize` 는 단위가 바뀐다). */
        template <typename TBytes>
        static float64 toMegabytes( TBytes bytes )
        {
            return static_cast<float64>( bytes ) / static_cast<float64>( constant::memory::kBytesPerMegabyte );
        }
        /**
         * @brief 지금부터 줄을 @p maxLines 개까지만 받습니다(`showAllLines` 면 상한을 두지 않는다). 넘친 줄은 세어 마지막 한 줄(`... N more`)로 적는다. `reset` 이 푼다.
         * @details 섹션마다 줄 수와 남은 수를 손으로 세면 상한 · 표시가 자리마다 갈려 글쓴이가 맡는다(고정 용량 HUD).
         */
        void setRemainingLineLimit( uint32 maxLines );
        /** @brief 줄 하나를 더합니다. @p style 이 `Warning` 이면 HUD 가 값을 경고색으로 그린다(실패 · 경고 상태에만). 상한을 넘으면 남은 수만 센다. */
        void addLine( string_view label, string_view value, DebugHUDLineStyle style = DebugHUDLineStyle::Neutral );
        /**
         * @brief 값을 printf 형식(`formatstring` — `%.1f` · `%#`)으로 적은 줄 하나를 더합니다. 128 바이트에서 자릅니다.
         * @details 정의는 `Dev/Engine/System/Console/DebugHUDSectionWriter.inl` 에 있다(이 헤더가 서식 헤더를 끌어오지 않게) — 부르는 .cpp 가 그것을 include 한다.
         */
        template <typename... Args>
        void addLineFormat( string_view label, string_view format, Args&&... args );
        /** @brief 오브젝트 @p object 를 가리키는 줄을 더합니다. 상한을 넘어 적지 않은 줄에는 걸지 않는다. */
        void addObjectLine( string_view label, string_view value, GameObjectHandle object );
        /** @brief 이번 갱신의 @p index 번 줄을 경고색으로 바꿉니다(예산 초과 — `DebugHUDRegistrySubsystem::isOverBudget`). */
        void markWarning( uint32 index ) { _listLine[index]._style = DebugHUDLineStyle::Warning; }
        /** @brief 막대 그래프를 겁니다(섹션마다 하나 — 다시 부르면 바꾼다). 값은 복사합니다. @p maxValue 가 막대 높이의 끝입니다. */
        void addGraph( const float32* pValue, uint32 count, float32 maxValue );

        /** @brief 이번 갱신에 적힌 줄입니다(`getLineCount` 개만 유효). */
        const DebugHUDLine&    getLineAt( uint32 index ) const { return _listLine[index]; }
        uint32                 getLineCount() const { return _lineCount; }
        bool                   hasGraph() const { return _listGraph.empty() == false; }
        const vector<float32>& getGraph() const { return _listGraph; }
        float32                getGraphMax() const { return _graphMax; }
        /**
         * @brief 씬 전체를 도는 섹션이 쓰는 순회 열쇠입니다(`GameplayDebugTarget::findTargetOrLowestIDComponent`).
         * @details 열쇠는 복사할 수 없어 칸에 두지 않는다. 열쇠를 받아 만들어진 글쓴이가 부를 때마다 임시로 만든다(.cpp 의 `PassKeyAccess` 접근 형식).
         *          본문을 .cpp 에 둔 까닭: 내보내는 클래스가 `PassKeyAccess` 를 물려받으면 MSVC 가 내보내지 않는 바탕 경고(C4275)를 낸다.
         */
        [[nodiscard]] SceneIterationKey getSceneIterationKey() const;

    private:
        static constexpr uint32 kNoLineLimit = 0xFFFFFFFFu;

        /** @brief 상한을 보지 않고 줄 칸 하나를 씁니다. */
        void storeLine( string_view label, string_view value, DebugHUDLineStyle style );

    private:
        vector<DebugHUDLine> _listLine;
        vector<float32>      _listGraph;
        float32              _graphMax;
        uint32               _lineCount;
        uint32               _lineLimit;        ///< 이 수 이상의 줄은 남은 수로만 센다(`setRemainingLineLimit`)
        uint32               _skippedLineCount; ///< 상한을 넘어 적지 않은 줄 수
        uint8                _bShowAllLines;    ///< 상한을 보지 않는다(`showAllLines`)
    };

    /** @brief 섹션 본문입니다 — 이미 있는 서비스에서 읽기만 하고 @p writer 에 적습니다(새 수집을 프레임에 더하지 않는다). 게임 스레드에서 부릅니다. */
    using DebugHUDSectionFunction = void ( * )( DebugHUDSectionWriter& writer );

    /** @brief 섹션이 월드에 그릴 때 받는 것입니다. */
    struct DebugHUDSectionDraw
    {
        Scene&           _scene; ///< 활성 씬(오브젝트 매니저가 있다)
        IDebugDrawQueue& _queue;
        const bool       _bShown; ///< 섹션이 켜져 있다. `DrawsWhileHidden` 이 아닌 섹션은 늘 true 다.
    };

    /** @brief 섹션이 도형을 그리는 본문입니다(씬 틱 뒤 프레임마다, 게임 스레드). 씬 뷰와 `-gv_debugDrawGameView` 의 게임 화면에 보입니다. */
    using DebugHUDSectionDrawFunction = void ( * )( const DebugHUDSectionDraw& draw );

    /** @brief 섹션 등록 줄의 플래그입니다. */
    ENUM( Flags )
    enum class DebugHUDSectionFlag : uint8
    {
        None              = 0,
        DefaultOn         = 1u << 0, ///< 사용자 설정이 없으면 켜진 섹션
        UsesFrameProfiler = 1u << 1, ///< `FrameProfilerSubsystem` 구간 · 카운터를 읽는다 — 보이는 동안 HUD 가 프로파일러를 켠다
        /**
         * 자동화 실행 상태 섹션 — 창이 보이는 시나리오 실행 동안 HUD 가 사용자 켜짐(`debug.hud` · `debug.hudSections`)과 무관하게 그리고, 그 밖에는 그리지 않는다.
         * 사용자 설정 파일에 아무것도 쓰지 않는다(실행 중에만 켜진다). 이 섹션만 보이는 동안 HUD 는 다른 섹션을 그리지 않는다(프로파일러를 켜지 않는다).
         */
        AutomationRun = 1u << 2,
        /** 그리기가 씬에 오브젝트를 세운다 — 꺼져 있을 때도 `_bShown` false 로 불러 걷게 한다. */
        DrawsWhileHidden = 1u << 3,
    };

    /** @brief 섹션 하나의 등록 줄입니다. 문자열 · 함수는 등록한 이미지(모듈)의 정적 저장소에 있습니다. */
    struct DebugHUDSectionRegistration
    {
        const utf8*                 _pName{};                ///< 명령 · 설정에 쓰는 이름(`fps` · `physics` — 공백 · 쉼표 · `-` 로 시작 금지, 대소문자 무시). 비주얼 로거의 분류 이름이기도 하다
        const utf8*                 _pTitle{};               ///< HUD 에 보이는 제목(개발 도구라 영어 고정)
        DebugHUDSectionFunction     _pFunc{};                ///< HUD 줄 본문(그리기만 하는 섹션은 nullptr)
        int32                       _order{};                ///< 작을수록 위(같으면 이름순)
        DebugHUDSectionFlag         _flags{};                ///< `DebugHUDSectionFlag`
        DebugHUDSectionDrawFunction _pDrawFunc{ nullptr };   ///< 월드에 그리는 본문(없으면 nullptr)
        const utf8*                 _pWatchGroup{ nullptr }; ///< 줄 본문 아래에 보일 감시 값 묶음 — 이름이 `<묶음>.` 으로 시작하는 씬 감시 값(없으면 nullptr)

        /** @brief `DebugHUDSectionFlag` 의 @p flag 가 켜져 있으면 true 입니다. */
        bool hasFlag( DebugHUDSectionFlag flag ) const { return EnumUtil::hasAnyFlag( _flags, flag ); }
        /** @brief 사용자가 켜고 끄는 섹션이면 true 입니다(자동화 실행 상태 섹션은 실행이 켠다 — 명령 · 설정 창 · 씬 뷰 HUD 의 목록에 넣지 않는다). */
        bool isUserSection() const { return hasFlag( DebugHUDSectionFlag::AutomationRun ) == false; }
    };

    /**
     * @class DebugHUDRegistrySubsystem
     * @brief 디버그 HUD 섹션의 레지스트리입니다(EngineDev 이미지에 하나 — 개발 도구 · 키트 · 게임이 등록하고, 모듈을 내리면 그 섹션이 빠집니다).
     * @details 섹션은 자기 .cpp 에 `SW_DEBUG_HUD_SECTION` 한 줄로 등록합니다(`SW_DEV_COMMAND` 와 같은 모양). 등록 · 해제마다 판 번호가 올라
     *          HUD 와 설정 창이 섹션 목록을 다시 짓습니다. 같은 이름 · 예약어(`on` · `off` · `list` · `corner` · `opacity` · `window`)는 경고와 함께 거절합니다.
     *          등록 · 해제(이미지 로더의 정적 초기화)와 조회(게임 스레드)가 잠금 하나로 등록 목록을 지킨다. 섹션 본문은 잠금 밖에서 부른다 —
     *          `getSections` 는 복사본을 돌려준다(HUD 가 보일 때만 부르는 Dev 전용 경로라 프레임 핫 경로가 아니다).
     */
    class SW_DEV_ENGINE_API DebugHUDRegistrySubsystem final : public Subsystem
    {
    public:
        /** @brief 프레임 시간 기록의 길이(프레임)입니다. */
        static constexpr uint32 kFrameHistoryCount = 120;
        /** @brief 남기는 끊김 기록 수입니다(넘으면 오래된 것부터 버린다). */
        static constexpr uint32 kMaxHitchCount = 8;

        /** @brief 끊긴 프레임 하나입니다. */
        struct FrameHitch
        {
            uint64  _frameNumber{ 0 };
            float32 _seconds{ 0.0f };
        };

        /** @brief 프레임 시간 하나를 기록합니다(게임 HUD 가 프레임마다 부른다). 30 FPS 보다 느린 프레임은 끊김 기록에도 남습니다. */
        void recordFrameSeconds( float32 seconds );
        /** @brief 지난 프레임 시간(초, 오래된 것부터)을 @p arrSecond 에 채우고 수를 돌려줍니다. */
        uint32 copyFrameHistory( float32 ( &arrSecond )[kFrameHistoryCount] ) const;
        /** @brief 끊김 기록(오래된 것부터)의 복사본입니다. */
        vector<FrameHitch> getHitches() const;

        SW_SUBSYSTEM_NAME( "DebugHUDRegistrySubsystem", MemoryTag::EngineMisc );

        DebugHUDRegistrySubsystem();

        /**
         * @brief 섹션을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 올리면 판 번호가 오르고, 구독이 풀리면 섹션이 빠지며 판 번호가 오른다.
         * @details 이름이 비었거나 · 예약어거나 · 이미 있거나 · 줄 본문과 그리기가 둘 다 없으면 빈 구독입니다. 구독은 잠금 밖에서 푼다(해제가 `_mutex` 를 잡는다).
         */
        [[nodiscard]] Subscription subscribeEntry( const DebugHUDSectionRegistration* pRegistration ) SW_EXCLUDES_LOCK( _mutex );
        /** @brief 이름(대소문자 무시)으로 섹션을 찾습니다. */
        const DebugHUDSectionRegistration* findSection( string_view name ) const;
        /** @brief 섹션 전부(순서 값 → 이름순)의 복사본입니다. 포인터는 이번 호출 안에서만 씁니다(모듈이 내려가면 빠진다). */
        vector<const DebugHUDSectionRegistration*> getSections() const;
        /** @brief 등록된 섹션 수입니다. */
        uint32 getCount() const;
        /** @brief 등록 · 해제마다 오르는 번호입니다(목록을 다시 지을 때를 안다). */
        uint64 getRevision() const;
        /** @brief @p name 이 명령의 예약어라 섹션 이름으로 쓸 수 없으면 true 입니다. */
        static bool isReservedName( string_view name );

        /**
         * @brief 대상을 보는 섹션(npc · movement · sequence · animrewind …)이 볼 오브젝트를 정합니다(무효 핸들은 지운다). 개발 명령 `debug.target` 과 씬 뷰 HUD(선택을 따른다)가 부른다.
         * @details 디버그 소스 표와 그것들이 함께 보는 대상을 한 곳에 둔다 — 언리얼 Gameplay Debugger 가 카테고리 목록과 선택 액터를 한 컨트롤러에 두는 자리다.
         *          대상은 이름이 아니라 핸들이다 — objectID 는 다시 쓰지 않으므로 이름이 겹치는 씬에서도, 대상이 사라진 뒤 같은 이름의 새 오브젝트로도 엉뚱하게 풀리지 않는다.
         */
        void setTarget( GameObjectHandle target );
        /** @brief 지금 대상입니다(무효면 정하지 않았다 — 섹션마다 자기 컴포넌트를 가진 첫 오브젝트를 본다). 활성 씬의 매니저로 푼다. */
        GameObjectHandle getTarget() const;

        /** @brief 디버그 명령(`debug.hide` · `debug.isolate`)이 그리기에서 뺀 오브젝트를 적어 둡니다. */
        void addRenderHidden( GameObjectHandle object );
        /** @brief 적어 둔 것을 넘기고 비웁니다(다시 그릴 때). */
        vector<GameObjectHandle> takeRenderHidden();

        /**
         * @brief 섹션 @p section 의 줄 @p label 에 상한 @p maxValue 를 겁니다(같은 줄이면 바꾼다). 값이 넘으면 HUD 가 경고색으로 그립니다.
         * @details shortcut: 이번 실행에만 남는다. 팀이 함께 쓰는 예산이 필요해지면 `Config/Dev` 데이터로 올린다.
         */
        void setBudget( string_view section, string_view label, float32 maxValue );
        /** @brief 건 예산을 모두 지웁니다. */
        void clearBudgets();
        /** @brief 줄 값의 첫 낱말이 수면 그 수입니다(`20.00 ms` → 20). 예산 판정과 값 정렬이 같은 규칙으로 읽는다. */
        static optional<float32> parseValueNumber( string_view value );
        /** @brief 줄 값 @p value 의 첫 낱말이 수이고 건 상한보다 크면 true 입니다. */
        bool isOverBudget( string_view section, string_view label, string_view value ) const;

    private:
        /** @brief 줄 하나의 예산입니다(`setBudget`). */
        struct Budget
        {
            string  _section;
            string  _label;
            float32 _maxValue{ 0.0f };
        };

        /** @brief `subscribeEntry` 의 구독 해제입니다. 잠금을 잡고 그 섹션을 빼고, 뺐으면 판 번호를 올린다. */
        void releaseEntry( const DebugHUDSectionRegistration* pRegistration ) SW_EXCLUDES_LOCK( _mutex );

    private:
        mutable mutex                              _mutex; ///< 등록 목록 · 판 번호를 지킨다(본문 호출은 잠금 밖)
        uint64 _revision                           SW_GUARDED_BY( _mutex );
        GameObjectHandle _target                   SW_GUARDED_BY( _mutex ); ///< `setTarget` 이 정한 대상(무효면 없음)
        vector<GameObjectHandle> _listRenderHidden SW_GUARDED_BY( _mutex ); ///< `addRenderHidden`
        vector<Budget> _listBudget                 SW_GUARDED_BY( _mutex );
        vector<float32> _listFrameSecond           SW_GUARDED_BY( _mutex );
        vector<FrameHitch> _listHitch              SW_GUARDED_BY( _mutex );
        uint64 _frameNumber                        SW_GUARDED_BY( _mutex );
        /** @brief (순서, 이름) 순 · 이름은 대소문자 무시. 해제가 `_mutex` · `_revision` 을 쓰므로 그 뒤에 두어 먼저 닫는다. */
        RegistrationList<const DebugHUDSectionRegistration> _registration SW_GUARDED_BY( _mutex );

        SW_SUBSYSTEM_SLOT( DebugHUDRegistrySubsystem, Required, GameVisible );
    };

    /**
     * @struct DebugHUDSectionState
     * @brief 섹션 켜짐을 적은 설정 글(`debug.hudSections` · `gv_debugHUDSections`)을 읽고 씁니다.
     * @details 글은 공백으로 나눈 낱말 목록이고, `이름` 은 켬 · `-이름` 은 끔입니다. 적히지 않은 섹션은 등록의 기본(`DefaultOn`)을 따릅니다 —
     *          그래서 새 모듈의 섹션은 저장된 글이 있어도 자기 기본으로 뜨고, 내린 모듈의 낱말은 지우지 않고 남깁니다.
     */
    struct SW_DEV_ENGINE_API DebugHUDSectionState
    {
        /** @brief @p stateText 에서 @p registration 이 켜져 있으면 true 입니다(같은 이름이 둘이면 뒤 것). */
        static bool isSectionShown( string_view stateText, const DebugHUDSectionRegistration& registration );
        /** @brief @p stateText 에서 @p name 의 낱말을 지우고, @p bShown 이 기본과 다르면 그 낱말을 끝에 붙인 글을 만듭니다. */
        static string makeStateText( string_view stateText, string_view name, bool bShown, bool bDefaultShown );
    };

    /** @brief `SW_DEBUG_HUD_SECTION` 이 두는 정적 등록자입니다. */
    using DebugHUDSectionAutoRegister = ModuleEntryAutoRegister<DebugHUDRegistrySubsystem, const DebugHUDSectionRegistration*>;
} // namespace sw

/**
 * @brief 디버그 HUD 섹션(범주)을 그 섹션의 .cpp 에서 등록합니다. 개발 전용 소스에만 둔다(배포 구성에는 이 헤더가 없다).
 * @param varName     파일 안에서 유일한 이름 조각(변수 이름용)
 * @param pName       명령 · 설정에 쓰는 이름(리터럴, `hud <이름> on`)
 * @param pTitle      HUD 에 보이는 제목
 * @param order       작을수록 위
 * @param flags       `DebugHUDSectionFlag` 의 조합
 * @param pFunc       `void( DebugHUDSectionWriter& )` 줄 본문(그리기만 하면 nullptr)
 * @param pDrawFunc   `void( const DebugHUDSectionDraw& )` 그리기 본문(없으면 nullptr)
 * @param pWatchGroup 함께 보일 감시 값 묶음 이름(없으면 nullptr)
 */
#define SW_DEBUG_HUD_CATEGORY( varName, pName, pTitle, order, flags, pFunc, pDrawFunc, pWatchGroup ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_DEBUG_HUD_CATEGORY" );                                       \
    SW_STATIC_REGISTRATION( debugHUDSection, ::sw::DebugHUDSectionRegistration, ::sw::DebugHUDSectionAutoRegister, varName, pName, pTitle, pFunc, order, flags, pDrawFunc, pWatchGroup )

/** @brief HUD 줄만 있는 섹션입니다(`SW_DEBUG_HUD_CATEGORY`). */
#define SW_DEBUG_HUD_SECTION( varName, pName, pTitle, order, flags, pFunc ) SW_DEBUG_HUD_CATEGORY( varName, pName, pTitle, order, flags, pFunc, nullptr, nullptr )
