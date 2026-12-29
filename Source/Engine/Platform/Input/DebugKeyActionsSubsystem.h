/**
 * @file DebugKeyActionsSubsystem.h
 * @brief 디버그 키 액션 맵(`EngineDefaultAssets::_debugKeyInputMap`)을 만들고 프레임마다 돌립니다. 서비스 범위의 서브시스템이고
 *        (`engine::EngineScopeUtil::getSubsystem<DebugKeyActionsSubsystem>()`), 호스트 루프(App)가 프레임마다 돌리고 개발 도구 · 개발 명령이 같은 창구로 읽습니다.
 * @details 이 클래스가 내주는 것은 입력 사실(그 액션이 이번 프레임에 발동했나)뿐입니다. 액션이 무엇을 뜻하는지(셰이더를 다시 베이크한다,
 *          모듈을 다시 올린다)는 그 장치를 가진 쪽이 정합니다 — 셰이더 리로드 단축키는 재컴파일기를 가진 개발 도구(`DevToolsHostSubsystem`)가 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/StructRows.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Content/AssetID.h"

#include "sw/config/DefaultInputActions.gen.h"

namespace sw
{
    class InputSubsystem;
    class InputMap;

    /**
     * @brief 호스트 · 개발 도구가 디버그 키 맵에서 묻는 액션입니다. 멤버마다 그 맵에서 만든 `DefaultInputActions` 이름을 들고, 맵을 만들 때 한 번 intern 한다.
     * @details 묻는 쪽은 멤버를 가리킨다(`wasActionTriggered( &DebugKeyActionNames::_pReloadShaders )`). 액션은 이 줄을 고르는 데만 쓰여 서수 열거를 두지 않는다 —
     *          액션을 더할 때 고치는 곳은 멤버 한 줄이다(CommonStructures 의 줄 구조체).
     */
    struct DebugKeyActionNames
    {
        const utf8* _pReloadShaders{ DefaultInputActions::kReloadShaders };
        const utf8* _pReloadGame{ DefaultInputActions::kReloadGame };
        const utf8* _pReloadEditor{ DefaultInputActions::kReloadEditor }; ///< 에디터 모드만
    };

    /**
     * @class DebugKeyActionsSubsystem
     * @brief 셸 디버그 InputMap 하나의 수명과 프레임 갱신입니다. 맵은 처음 `update` 할 때 만듭니다(그 전과 Shipping 에서는 없다).
     * @details 서비스 범위에 서는 까닭: 엔진의 값 멤버로 두면 호스트 · 개발 도구가 엔진을 거쳐 읽는 전달 함수가 늘어난다.
     *          맵이 입력 매니저(기동 단계)를 가리키므로, 엔진 종료가 기동 단계를 내린 뒤 · 해제하기 전에 `reset` 을 부른다(`Engine::shutdown`).
     */
    class SW_API DebugKeyActionsSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "DebugKeyActionsSubsystem", MemoryTag::EngineMisc );

        DebugKeyActionsSubsystem();
        ~DebugKeyActionsSubsystem() override;

        DebugKeyActionsSubsystem( const DebugKeyActionsSubsystem& )            = delete;
        DebugKeyActionsSubsystem& operator=( const DebugKeyActionsSubsystem& ) = delete;

        /** @brief 맵을 놓습니다(`reset`). 엔진 종료는 그 전에 입력 매니저가 사라지기 전 자리에서 이미 놓았다. */
        void shutdownSubsystem() override { reset(); }

        /**
         * @brief 맵을 (처음이면 만들고) @p inputManager 에 붙여 한 프레임 돌립니다. 타이틀 레이어는 끕니다 — 셸 단축키는 화면과 상관없이 받는다.
         */
        void update( InputSubsystem& inputManager, RealSeconds deltaTime );
        /** @brief 맵을 놓습니다. 맵이 입력 매니저를 가리키므로 입력 매니저를 없애기 전에 부릅니다(다음 `update` 가 다시 만든다). */
        void reset();

        /**
         * @brief 해당 액션이 이번 프레임에 발동했는지 반환합니다. 맵이 아직 없으면 false 입니다.
         * @details 이름 글 대신 액션 줄(`DebugKeyActionNames` 의 멤버)을 받는다 — 프레임마다 묻는 쪽이 글을 넘기면 묻을 때마다 intern 한다. 다른 액션은 `getInputMap` 으로 묻는다.
         */
        bool wasActionTriggered( const utf8* DebugKeyActionNames::* pAction ) const;
        /** @brief 셸 InputMap 입니다(처음 `update` 전에는 nullptr). */
        InputMap* getInputMap() const { return _mapDebugAction.get(); }

        // ------------------------------------------------------------------------------
        // 플레이어별 재배치 — 콘솔을 여는 키 같은 디버그 키를 사용자가 바꾼 것을 사용자 폴더에 둡니다.
        // ------------------------------------------------------------------------------
        /** @brief 사용자 바인딩 파일의 이름입니다. 사용자 설정 파일(`usersettings.json`)과 같은 폴더에 둡니다. */
        static constexpr const utf8* kUserBindingsFileName = "debugkeys.xml";
        /**
         * @brief 사용자 설정 파일 경로 @p userSettingsFilePath 와 같은 폴더의 사용자 바인딩 파일 경로입니다. 설정 파일 경로가 비었으면(테스트, 헤드리스) 빈 경로입니다.
         * @details 자동화가 사용자 설정 파일 자리를 옮기면(무인 실행 · `-gv_userSettingsFile`) 이 파일도 같이 옮겨 간다.
         */
        static AbsolutePath makeUserBindingsPath( const AbsolutePath& userSettingsFilePath );
        /**
         * @brief 이 디버그 키 맵의 사용자 바인딩 파일 경로를 정합니다(`makeUserBindingsPath`). 맵을 처음 만들 때 이 파일의 재배치를 읽으므로 첫 `update` 전에 부릅니다.
         *        파일 형식은 게임 · 에디터 재배치와 같은 `<UserBindings>`(`InputRemapSerializer`)입니다.
         *        빈 경로면 읽지도 저장하지도 않습니다(테스트, 헤드리스).
         */
        void          setUserBindingsPath( const AbsolutePath& filePath ) { _userBindingsPath = filePath; }
        const string& getUserBindingsPath() const { return _userBindingsPath.str(); }
        /** @brief 디버그 키 맵의 재배치를 사용자 파일에 저장합니다. 경로가 없으면 false 입니다. */
        [[nodiscard]] bool saveUserBindings() const;

    private:
        /**
         * @brief 디버그 키 액션 맵을 InputMap 에셋 @p assetID 에서 만듭니다.
         * @details id 가 비었거나 읽지 못하면 오류를 남기고 빈 맵을 돌려줍니다. 손으로 적은 바인딩으로 바꿔 끼우지 않습니다 —
         *          그 내용은 에셋과 따로 낡고, 실패를 가립니다.
         */
        static unique_ptr<InputMap> createInputMap( const AssetID& assetID );

    private:
        using ActionRows = StructRows<DebugKeyActionNames, const utf8*>;

        unique_ptr<InputMap> _mapDebugAction;
        AbsolutePath         _userBindingsPath;                  ///< 맵을 만들 때 정한 사용자 바인딩 파일 경로입니다(빈 값 = 저장하지 않는다).
        hashed_string        _arrActionName[ActionRows::kCount]; ///< `DebugKeyActionNames` 줄 순서의 이름(맵을 만들 때 채운다)
        hashed_string        _titleLayerName;                    ///< 프레임마다 끄는 타이틀 레이어 이름(맵을 만들 때 채운다)

        SW_SUBSYSTEM_SLOT( DebugKeyActionsSubsystem, Required, HostOnly );
    };
} // namespace sw
