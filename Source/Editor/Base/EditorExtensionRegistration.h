/**
 * @file EditorExtensionRegistration.h
 * @brief 에디터 확장(패널, 팝업, 인스펙터, 뷰포트 시각화) 등록 줄의 기반 · 모듈 등록자 · 등록 매크로(`SW_EDITOR_REGISTER`)입니다. 읽기와 올리기는 공용 `NamedEntryRegistry<종류>` 로 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include <type_traits>

// MVVM View 번역 단위(에디터 View 부분 · 확장의 `Model` 밖 .cpp)는 빌드가 SW_EDITOR_PANEL_VIEW=1 을 준다. 등록 매크로(명령 · 화면 도구)가 이 값으로 View 에서 지을 수 있는 줄을 가른다.
#ifndef SW_EDITOR_PANEL_VIEW
    #define SW_EDITOR_PANEL_VIEW 0
#endif

namespace sw::editor
{
    /**
     * @struct EditorExtensionRegistration
     * @brief 레지스트리 항목의 공통 헤더입니다. 종류별 항목(`EditorPanelRegistration` 등)이 이것을 상속해 필드를 추가합니다.
     * @details 문자열은 리터럴이어야 한다. 레지스트리는 포인터만 보관하고 복사하지 않는다.
     */
    struct EditorExtensionRegistration
    {
        const utf8* _pID;   ///< 종류 안에서 유일한 id. 같은 id 의 두 번째 등록은 거절된다
        int32       _order; ///< 표시 순서. 작을수록 앞이고, 같으면 id 사전순이다

        /** @brief 모듈을 내릴 때 떼는 차례(`ModuleObjectAutoRegister::getDetachPass`)입니다. 다른 등록의 인스턴스가 쓰는 종류만 키운다. */
        static constexpr uint32 kDetachPass = 0;
        /** @brief 떼기 직전에 불립니다(`EditorExtensionAutoRegister::detach`). 기본은 할 일이 없다 — 종류가 같은 이름으로 가린다(환경설정은 저장한다). */
        static void onDetaching( const EditorExtensionRegistration& /*registration*/ ) {}
        /** @brief 목록에 붙은 직후(`attach`) 부릅니다. 종류가 같은 이름의 정적 함수로 덮는다(붙는 순간 할 일 — 예: 결속기는 이미 있는 UI 컨텍스트를 건다). */
        static void onAttached( const EditorExtensionRegistration& /*registration*/ ) {}
        /** @brief 확장 하나를 기본 생성자로 만드는 함수입니다. 만들기 칸(`_pCreate`)이 있는 종류의 등록 줄이 `&EditorExtensionRegistration::makeExtension<TExtension>` 로 넘긴다. @p TBase 는 그 칸의 형식에서 나온다. */
        template <typename TExtension, typename TBase>
        [[nodiscard]] static unique_ptr<TBase> makeExtension()
        {
            return make_unique<TExtension>();
        }

        /** @brief `NamedEntryRegistry` 가 찾기 · 겹침에 쓰는 이름(id)입니다. */
        const utf8* getEntryName() const { return _pID; }
        /** @brief `NamedEntryRegistry` 가 (순서, id) 자리를 정하는 값입니다. */
        int32 getEntryOrder() const { return _order; }
    };

    /**
     * @brief 한 종류의 등록 목록입니다. 공용 `RegistrationList` 그대로 — (순서, id) 사전순, id 필수, 중복 거절, 세대 번호(`getGeneration`).
     * @details 정적 초기화 순서는 번역 단위 사이에서 정해지지 않으므로 등록 순서가 아니라 `_order` 가 표시 순서를 정한다. 인스턴스를 만들어 두는 매니저(패널 · 인스펙터 ·
     *          팝업 · 커맨드)는 자기가 맞춘 세대와 다르면 다시 맞춘다 — 빠짐을 알리는 전역 신호는 없다. 모듈을 내릴 때는 떼기 차례마다
     *          `ModulePhase::ObjectsDetached` 알림이 맞출 때를 알린다(그 모듈의 코드가 살아 있을 때).
     */
    using EditorExtensionRegistrationList = RegistrationList<const EditorExtensionRegistration>;

    /**
     * @brief 등록 줄 종류 구조체 안에 둡니다. 종류 이름 `kEntryType`(거절 로그 · 목록 덤프)과 그 종류의 목록을 돌려주는 내보낸 함수 `getEntries` 를 선언한다.
     * @details 종류는 공용 `NamedEntryRegistry<종류>` 로 읽고 올린다. 목록은 EditorModule 이미지에 하나다. 템플릿 안 함수 정적이면 DLL 마다 사본이 생겨 확장의 등록이
     *          EditorModule 에 보이지 않으므로, 정의는 종류의 .cpp(EditorModule)에서 `SW_DEFINE_REGISTRY( X::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )` 로 한다. 목록은 EditorModule 을 언로드할 때 사라지고,
     *          확장 모듈은 EditorModule 에 의존하므로 늘 먼저 내려간다.
     */
#define SW_EDITOR_EXTENSION_TYPE( pTypeName )                                                   \
    static constexpr const utf8*                                        kEntryType = pTypeName; \
    SW_EDITOR_API static ::sw::editor::EditorExtensionRegistrationList& getEntries()

    /**
     * @class EditorExtensionAutoRegister
     * @brief 확장의 코드 파일에 정적 객체로 두면, 그 모듈을 올릴 때 항목을 등록하고(`attach`) 내리기 전에 뺍니다(`detach`).
     * @details 만들 때는 링크 때 목록에만 달린다(`ModuleObjectAutoRegister`) — 핫 리로드가 새 이미지를 먼저 올려도 옛 이미지의 같은 id 와 부딪히지 않는다.
     *          빼면 목록의 세대가 오르고, 떼기 차례가 끝날 때(`ModulePhase::ObjectsDetached`) 에디터가 그 줄로 만든 인스턴스를 거둔다 — 코드 주소로 고르지 않는다.
     *          EditorModule 과 확장 모듈은 DLL 이므로 소스의 오브젝트 파일이 모두 링크된다. 아무도 참조하지 않는 등록자도 버려지지 않는다.
     *          직접 쓰지 말고 `SW_EDITOR_REGISTER` 나 그것을 감싼 매크로(`SW_EDITOR_PANEL` · `SW_EDITOR_COMMAND`)를 쓴다. 붙은 뒤 `TRegistration::onAttached`, 빼기 전에 `TRegistration::onDetaching` 을 부른다.
     */
    template <typename TRegistration>
    class EditorExtensionAutoRegister : public ModuleObjectAutoRegister
    {
        static_assert( std::is_base_of_v<EditorExtensionRegistration, TRegistration>, "등록 줄은 EditorExtensionRegistration 을 상속해야 합니다" );

    public:
        explicit EditorExtensionAutoRegister( const TRegistration& registration ) noexcept // 정적 등록자 계약: 던질 길은 메모리 부족뿐이다(`StaticAutoRegisterSite`)
            : _registration{ registration }
            , _subscription{}
        {
            (void)TRegistration::getEntries(); // 목록을 먼저 세운다 — 같은 이미지의 목록이 이 등록자보다 먼저 사라지지 않게(정적 소멸은 역순)
        }

        EditorExtensionAutoRegister( const EditorExtensionAutoRegister& )            = delete;
        EditorExtensionAutoRegister& operator=( const EditorExtensionAutoRegister& ) = delete;

        void attach( const ISubsystemLocator& /*scope*/ ) override
        {
            _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 줄이라 빈 구독을 받는다
            _subscription = NamedEntryRegistry<TRegistration>::subscribeEntry( &_registration );
            if ( _subscription.isActive() )
                TRegistration::onAttached( _registration );
        }
        void detach( const ISubsystemLocator& /*scope*/ ) override
        {
            if ( _subscription.isActive() == false )
                return;
            TRegistration::onDetaching( _registration ); // 줄이 목록에 있을 때 부른다(환경설정은 여기서 파일에 쓴다)
            _subscription.reset();                       // 그 자리에서 빠지고 세대가 오른다. 이 떼기 차례의 ObjectsDetached 알림이 빠진 목록을 본다
        }
        uint32 getDetachPass() const override { return TRegistration::kDetachPass; }

    private:
        TRegistration _registration;
        Subscription  _subscription; ///< 줄 다음에 선언한다. 소멸은 역순이라 붙은 채 사라져도(프로세스 끝) 구독이 먼저 풀려 줄이 목록에서 빠진다
    };
} // namespace sw::editor

/**
 * @brief 등록 항목 하나를 이 파일의 정적 등록자로 둡니다(`namespace sw::editor` 안, 함수 밖). 패널 · 명령 · 서브시스템 · 에셋 종류 · 화면 도구는 이것을 감싼 매크로를 쓰고, 나머지 종류는 이 줄을 바로 씁니다.
 * @param TRegistration 종류의 한 낱말 이름입니다. 정적 이름의 앞머리로도 써서 종류가 다르면 @p name 이 같아도 부딪히지 않는다.
 * @param name 종류 안에서 유일한 식별자 조각이며 보통 타입 이름입니다. 유니티 빌드가 여러 .cpp 를 한 번역 단위로 합친다.
 * @param ...  항목의 칸입니다. 첫째는 `{ id, 순서 }`(순서를 쓰지 않는 종류는 0)이고 나머지는 종류의 칸 차례다.
 * @code
 *     SW_EDITOR_REGISTER( EditorFrameStepRegistration, Panels, { "panels", EditorFrameStepOrder::kPanels }, &runPanels );
 *     SW_EDITOR_REGISTER( EditorPopupRegistration, QuickSearchPopup, { QuickSearchPopup::kPopupID, 100 }, &EditorExtensionRegistration::makeExtension<QuickSearchPopup> );
 * @endcode
 */
#define SW_EDITOR_REGISTER( TRegistration, name, ... )                                          \
    static ::sw::editor::EditorExtensionAutoRegister<TRegistration> sw_##TRegistration##_##name \
    {                                                                                           \
        TRegistration                                                                           \
        {                                                                                       \
            __VA_ARGS__                                                                         \
        }                                                                                       \
    }
