/**
 * @file ModuleAutoRegisterHeads.h
 * @brief 동적으로 로드한 모듈의 리플렉션 타입(컴포넌트 생성 함수 포함)과 전역 변수를 등록 · 정리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    struct EngineDefaultSettingsAutoRegister;
    struct GlobalVariableAutoRegister;
    class ModuleObjectAutoRegister;
    class ModuleSubsystemAutoRegister;

    namespace engine
    {
        /**
         * @struct ModuleAutoRegisterHeads
         * @brief 라이브러리 하나의 정적 등록자 목록 머리 모음입니다. 핫 리로드는 이 묶음째 떼어 두었다 커밋 때 올리고, 중단하면 되돌립니다.
         * @details 등록자 종류를 늘리면 여기 칸 하나와 함께 `ModuleRegistrationUtil::peekGlobalAutoRegisterHeads` · `ModuleRegistrationUtil::setGlobalAutoRegisterHeads` 에 한 줄씩, 올리고 내리는 단계
         *          (`ModuleRegistrationUtil::registerModuleTypes` · `ModuleRegistrationUtil::unregisterModuleTypes`)를 더한다. 핫 리로드 쪽은 고칠 것이 없다.
         */
        struct ModuleAutoRegisterHeads
        {
            TypeAutoRegister*            _pType{ nullptr };
            EnumAutoRegister*            _pEnum{ nullptr };
            GlobalVariableAutoRegister*  _pVariable{ nullptr };  ///< 타입과 달리 캐시해 두었다 다시 쓰지 않는다 — 같은 이름을 두 번 올리면 매니저가 경고하고 무시하므로, 새로 뗀 것만 올린다.
            ModuleObjectAutoRegister*    _pObject{ nullptr };    ///< 변수와 같다 — 새로 뗀 것만 붙이고(`attach`), 모듈을 내리기 전에 뗀다(`detach`).
            ModuleSubsystemAutoRegister* _pSubsystem{ nullptr }; ///< 변수와 같다 — 새로 뗀 것만 모듈 이름의 자식 범위에 세우고(`ModuleRegistrationHostSubsystem::mountModule`), 모듈을 내리기 전에 걷는다.
            /// 변수와 같다. 새로 뗀 것만 모듈 이름으로 읽어 칸에 걸고(`EngineDefaultAssetsSubsystem::loadDefaultSettings`), 모듈을 내리기 전에 뗀다. 호스트 몫은 기동이 엔진 기본 에셋을 읽은 뒤 걷는다.
            const EngineDefaultSettingsAutoRegister* _pDefaultSettings{ nullptr };
        };

        /** @brief 모듈 이미지의 정적 등록자를 떼고 올리고 내립니다. */
        struct SW_API ModuleRegistrationUtil
        {
            /** @brief 전역 머리들을 그대로 읽습니다(비우지 않습니다). */
            [[nodiscard]] static ModuleAutoRegisterHeads peekGlobalAutoRegisterHeads();

            /** @brief 전역 머리들을 @p heads 로 놓습니다. 기본값을 넘기면 모두 비웁니다(올린 쪽이 걷어 간 뒤, 또는 중단한 로드를 되돌릴 때). */
            static void setGlobalAutoRegisterHeads( const ModuleAutoRegisterHeads& heads );

            /**
             * @brief 동적 모듈 하나의 이름 찍힌 등록자(전역 변수)가 모두 @p moduleName 의 것인지 봅니다.
             * @details 등록자는 정의한 대상의 이름(`SW_GAME_AUTO_REGISTER_MODULE`)으로 오르고 그 이름으로 내린다. 올리는 쪽 이름과 다르면 다른 이미지(먼저 올려야 할 공용 모듈)의
             *          등록자가 섞인 것이다 — 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool verifyModuleAutoRegisterNames( string_view moduleName, const ModuleAutoRegisterHeads& heads );

            /**
             * @brief @p heads 로부터 모듈의 타입 · 전역 변수 · 모듈 서브시스템 · 등록 줄을 올립니다(`ModuleAutoRegisterHeads` 참고). 컴포넌트 생성 함수는 타입(`TypeInfo::_addComponent`)과 함께 오릅니다.
             * @details @p heads 는 `ModuleRegistrationUtil::verifyModuleAutoRegisterNames` 를 지난 것이다. 동적 모듈은 이미지를 쥔 `ModuleLibrary::registerTypes` 하나로 부른다 — 머리와 등록 깃발이 한 수명에 묶인다.
             * @return 기본 설정을 못 읽었거나 모듈 서브시스템이 서지 못하면 그때까지 올린 것을 걷고(`ModuleRegistrationUtil::unregisterModuleTypes`) false 입니다. 까닭은 그 단계가 로그로 남겼다.
             */
            [[nodiscard]] static bool registerModuleTypes( string_view moduleName, const ModuleAutoRegisterHeads& heads );

            /**
             * @brief 기동 때 호스트에 링크된 라이브러리(Engine · App · Server · DevTools, 배포는 정적 링크한 모든 모듈)의 등록자를 걷어 올립니다(`ReflectionSubsystem`).
             * @details 여러 대상의 등록자가 한 이미지에 있어 이름을 대조하지 않는다 — 각자 찍힌 이름으로 오르고, 호스트 라이브러리는 내리지 않는다.
             * @return 호스트의 모듈 서브시스템이 서지 못하면 false 입니다(기동 실패). 호스트 라이브러리는 내리지 않으므로 걷지 않는다.
             */
            [[nodiscard]] static bool registerHostLibraryTypes();

            /**
             * @brief enum 전역 변수가 열거자 이름(`-gv_rhiBackend=Vulkan`)을 받도록 리플렉션 enum 표를 파서로 겁니다. 엔진 타입을 등록한 뒤 부릅니다.
             * @return 명령줄에서 받아 둔 이름 가운데 모르는 열거자가 있으면 false 입니다 — 기동은 멈춥니다(모르는 값으로 기본값을 쓰며 돌지 않게).
             */
            [[nodiscard]] static bool registerGlobalVariableEnumNames();

            /** @brief `ModuleRegistrationUtil::registerGlobalVariableEnumNames` 가 건 파서를 뗍니다. TypeRegistry 를 놓기 전에 부릅니다. */
            static void unregisterGlobalVariableEnumNames();

            /**
             * @brief DLL 언로드 직전: 구독자에게 알리고(`ModulePhase::Unloading`), 모듈의 등록자를 떼고(`ModuleObjectAutoRegister::detach`),
             *        해당 모듈 타입의 살아 있는 컴포넌트를 지우고, 모듈 서브시스템의 자식 범위를 걷고(`ModuleRegistrationHostSubsystem::unmountModule`),
             *        리플렉션 타입(생성 함수 포함) · 전역 변수를 정리합니다.
             * @details 레지스트리 연산이라 구성과 무관하게 있다(배포도 게임 인스턴스를 내릴 때 같은 길로 부른다 — 정적 링크라 그 이름으로 오른 것이 없으면 할 일이 없다).
             */
            static void unregisterModuleTypes( string_view moduleName );
        };

    } // namespace engine
} // namespace sw
