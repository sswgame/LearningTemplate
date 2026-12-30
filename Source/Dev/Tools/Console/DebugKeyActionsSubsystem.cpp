#include "pch.h"

#include "Dev/Tools/Console/DebugKeyActionsSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    namespace
    {
        constexpr DebugKeyActionNames kDebugKeyActionNames{};
    } // namespace

    DebugKeyActionsSubsystem::DebugKeyActionsSubsystem()
        : _mapDebugAction{ nullptr }
        , _userBindingsPath{}
        , _arrActionName{}
        , _titleLayerName{}
    {
    }

    DebugKeyActionsSubsystem::~DebugKeyActionsSubsystem() = default;

    void DebugKeyActionsSubsystem::update( InputSubsystem& inputManager, RealSeconds deltaTime )
    {
        if ( _mapDebugAction == nullptr )
        {
            _mapDebugAction = createInputMap( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._debugKeyInputMap.get() } );
            // 이름은 여기서 한 번 intern 한다 — 프레임마다 묻는 이름을 글로 넘기면 묻을 때마다 이름 풀의 샤드 잠금을 지난다. 생성자는 풀보다 먼저 설 수 있어 쓰지 않는다.
            const span<const utf8* const> listActionText = ActionRows::view( kDebugKeyActionNames );
            for ( size_t actionIndex = 0; actionIndex < listActionText.size(); ++actionIndex )
            {
                _arrActionName[actionIndex] = hashed_string( listActionText[actionIndex] );
            }
            _titleLayerName   = hashed_string( DefaultInputActions::Layer::kTitle );
            _userBindingsPath = makeUserBindingsPath( engine::EngineScopeUtil::getSubsystem<UserSettingsSubsystem>().getUserFilePath() );
            // 플레이어가 디버그 키(콘솔 여는 키 …)를 바꿨으면 에셋의 기본 위에 입힌다. 읽지 못한 파일은 로그가 알리고 기본 키로 돈다.
            if ( _userBindingsPath.empty() == false )
                (void)InputRemapSerializer::load( *_mapDebugAction, _userBindingsPath ); // 실패는 load 가 경고 · 오류로 남긴다
        }

        // _mapDebugAction 은 위에서 처음 한 번 만든 뒤로 계속 있으므로 nullptr 일 수 없다.

        if ( _mapDebugAction->getDef().hasLayer( _titleLayerName ) )
            _mapDebugAction->editDef()->setLayerEnabled( _titleLayerName, false );
        _mapDebugAction->setInputSubsystem( &inputManager );
        _mapDebugAction->update( deltaTime.count() );
    }

    void DebugKeyActionsSubsystem::shutdownSubsystem()
    {
        _mapDebugAction.reset();
    }

    span<const utf8* const> DebugKeyActionsSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { InputSubsystem::kSubsystemName }; // 맵이 입력 매니저를 가리킨다
        return kArrDependency;
    }

    unique_ptr<InputMap> DebugKeyActionsSubsystem::createInputMap( const AssetID& assetID )
    {
        const string_view     inputMapPath = assetID.view();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        unique_ptr<InputMap>  map = make_unique<InputMap>();
        // 셸 단축키와 개발 콘솔은 콘솔이 키보드를 쥔 동안에도 키를 받아야 한다(닫는 키 · 편집 키).
        map->setKeyboardFocusIgnored( true );
        // 리로드 단축키(Ctrl+F6~F8)는 에디터 패널이 키보드를 쥔 편집 모드에서도 받는다. 맨 키(`~`)는 여전히 가린다.
        map->setToolShortcutReader( true );
        if ( inputMapPath.empty() || map->loadFromAsset( assetID ) == false )
        {
            map->clear();
            SW_LOG_ERROR_ID( "DebugKeyActionsSubsystem.DebugKeyMapCould", "Debug key map '%#' could not be loaded - debug key actions stay unbound", inputMapPath );
        }
        return map;
    }

    bool DebugKeyActionsSubsystem::wasActionTriggered( const utf8* DebugKeyActionNames::* pAction ) const
    {
        if ( _mapDebugAction == nullptr )
            return false;
        return _mapDebugAction->wasActionTriggered( _arrActionName[ActionRows::getIndex( kDebugKeyActionNames, pAction )] );
    }

    AbsolutePath DebugKeyActionsSubsystem::makeUserBindingsPath( const AbsolutePath& userSettingsFilePath )
    {
        if ( userSettingsFilePath.empty() )
            return {};
        return userSettingsFilePath.getParent().join( kUserBindingsFileName );
    }

    bool DebugKeyActionsSubsystem::saveUserBindings() const
    {
        if ( _mapDebugAction == nullptr )
            return false;
        return InputRemapSerializer::save( _mapDebugAction->getDef(), _userBindingsPath );
    }

    // 셸 디버그 키 맵 — 개발 계층이 프레임마다 돌리고 개발 도구 · 개발 명령이 읽는다. 맵은 처음 돌 때 만든다.
    SW_ENGINE_SUBSYSTEM( DebugKeyActionsSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
