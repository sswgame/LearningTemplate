#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsFileContent.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 사용자 폴더의 설정 파일 경로입니다. Windows 는 `%LOCALAPPDATA%/SWEngine/<game>/usersettings.json` 이고,
         *        Linux 는 `$XDG_CONFIG_HOME`(없으면 `~/.config`)`/swengine/<game>/usersettings.json` 입니다. 사용자 폴더를 모르면 `<game>/` 를 씁니다(`UserDataPath::getConfigFolder`).
         */
        AbsolutePath makeDefaultUserFilePath( string_view gameName )
        {
            return UserDataPath::getConfigFolder( gameName ).join( UserSettingsFileContent::kFileName );
        }
    } // namespace

    // ------------------------------------------------------------------------------
    // 값 표
    // ------------------------------------------------------------------------------
    const string& UserSettingsSubsystem::ValueTable::getEffective( uint32 settingIndex ) const
    {
        const Row& row = _listRow[settingIndex];
        return row._pendingValue.has_value() ? *row._pendingValue : row._committedValue;
    }

    void UserSettingsSubsystem::ValueTable::append( const string& defaultValue )
    {
        Row row;
        row._defaultValue   = defaultValue;
        row._committedValue = defaultValue;
        _listRow.push_back( std::move( row ) );
    }

    void UserSettingsSubsystem::ValueTable::setDefault( uint32 settingIndex, const string& value )
    {
        Row& row = _listRow[settingIndex];
        if ( row._committedValue == row._defaultValue )
            row._committedValue = value;
        row._defaultValue = value;
    }

    void UserSettingsSubsystem::ValueTable::captureStartup( uint32 settingIndex )
    {
        Row& row          = _listRow[settingIndex];
        row._startupValue = row._committedValue;
    }

    void UserSettingsSubsystem::ValueTable::setPending( uint32 settingIndex, const string& value )
    {
        Row& row = _listRow[settingIndex];
        if ( value == row._committedValue )
            row._pendingValue.reset();
        else
            row._pendingValue = value;
    }

    void UserSettingsSubsystem::ValueTable::commitPending( uint32 settingIndex )
    {
        Row& row            = _listRow[settingIndex];
        row._committedValue = *row._pendingValue;
        row._pendingValue.reset();
    }

    bool UserSettingsSubsystem::ValueTable::discardPending( uint32 settingIndex )
    {
        Row&       row      = _listRow[settingIndex];
        const bool bChanged = row._pendingValue.has_value() && *row._pendingValue != row._committedValue;
        row._pendingValue.reset();
        return bChanged;
    }

    void UserSettingsSubsystem::ValueTable::resetToDefaults()
    {
        for ( Row& row : _listRow )
        {
            row._committedValue = row._defaultValue;
            row._pendingValue.reset();
        }
    }

    // ------------------------------------------------------------------------------
    // 확인 대기
    // ------------------------------------------------------------------------------
    void UserSettingsSubsystem::ConfirmCountdown::hold( uint32 settingIndex, const string& confirmedValue )
    {
        if ( findHeldValue( settingIndex ) == nullptr )
            _listHeld.push_back( HeldValue{ settingIndex, confirmedValue } );
    }

    const string* UserSettingsSubsystem::ConfirmCountdown::findHeldValue( uint32 settingIndex ) const
    {
        const HeldValue* const pHeld = VectorUtil::findBy<&HeldValue::_settingIndex>( _listHeld, settingIndex );
        return pHeld != nullptr ? &pHeld->_value : nullptr;
    }

    vector<UserSettingsSubsystem::ConfirmCountdown::HeldValue> UserSettingsSubsystem::ConfirmCountdown::release()
    {
        vector<HeldValue> listHeld = std::move( _listHeld );
        *this                      = {};
        return listHeld;
    }

    // ------------------------------------------------------------------------------
    // 사용자 파일
    // ------------------------------------------------------------------------------
    optional<string> UserSettingsSubsystem::UserFile::readText() const
    {
        if ( _path.empty() || FileUtil::exists( _path ) == false )
            return nullopt;
        string text;
        if ( FileUtil::readTextFile( _path, text ).has_value() )
            return text;
        moveAside( UserSettingsFileReadResult::Unreadable );
        return nullopt;
    }

    UserSettingsFileReadResult UserSettingsSubsystem::UserFile::parse( string_view jsonText, string_view sourceName, const UserSettingsSchema& schema, vector<UserSettingsFileEntry>& outListEntry )
    {
        UserSettingsFileContent          content;
        const UserSettingsFileReadResult result = content.parseJSON( jsonText, sourceName, schema );
        if ( result != UserSettingsFileReadResult::Read )
            return result;

        outListEntry.clear();
        _carried = UserSettingsFileContent{ {}, std::move( content._listForeignOwner ) };
        for ( UserSettingsFileEntry& entry : content._listEntry )
        {
            if ( schema.findSettingIndex( hashed_string( entry._key ) ).has_value() )
            {
                outListEntry.push_back( std::move( entry ) );
                continue;
            }
            SW_LOG_INFO_ID( "UserSettings.UnknownKeyKept", "User settings '%#': kept unknown key '%#' as written", sourceName, entry._key );
            _carried._listEntry.push_back( std::move( entry ) );
        }
        return result;
    }

    void UserSettingsSubsystem::UserFile::moveAside( UserSettingsFileReadResult reason ) const
    {
        const bool                               bNewer      = reason == UserSettingsFileReadResult::NewerThanBuild;
        const AbsolutePath                       asidePath   = _path.appendSuffix( bNewer ? ".newer" : ".corrupt" );
        const bool                               bMovedAside = FileUtil::copyFile( _path, asidePath ).has_value() && FileUtil::removeFile( _path ).has_value();
        StringBuilder<constant::buffer::kMax512> movedText;
        if ( bMovedAside )
            movedText.appendFormat( "moved to '%#'", asidePath.str() );
        else
            movedText.append( "could not be moved aside" );
        if ( bNewer )
            SW_LOG_WARNING_ID( "UserSettings.FileNewerThanBuild", "User settings '%#' were written by a newer build - %# and starting from defaults", _path.str(), movedText.view() );
        else
            SW_LOG_ERROR_ID( "UserSettings.FileUnreadable", "User settings '%#' could not be read - %# and starting from a fresh file", _path.str(), movedText.view() );
    }

    bool UserSettingsSubsystem::UserFile::write( const UserSettingsSchema& schema, const vector<UserSettingsFileEntry::WriteEntry>& listEntry ) const
    {
        const expected<string> text = _carried.makeJSON( schema, listEntry );
        if ( text.has_value() == false )
        {
            SW_LOG_WARNING_ID( "UserSettings.UserSettingsNotWritable", "User settings '%#' were not written: %#", _path.str(), text.error() );
            return false;
        }
        // 로컬 저장 슬롯(GameFramework)이 아니라 FileUtil 의 원자 쓰기다. Engine 이 GameFramework 를 볼 수 없고, 사람이 고치는 평문 JSON 이다(언리얼 GameUserSettings.ini 자리).
        // 교체 재시도 sleep 이 이 안에 있다(`FileUtil::writeAtomically`, Core 라 프로파일러를 못 쓴다). 서비스가 묶이기 전 호출은 계측 없이 쓴다.
        const auto writeText = [this, &text]
        { return FileUtil::writeFile( _path, *text, FileUtil::WriteParams{ FileUtil::WriteParams::SyncMode::Durable } ).has_value(); };
        const bool bWritten = [&writeText]
        {
            if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
                return writeText();
            SW_PROFILE_SCOPE( "GT.Settings.save" ); // 범위 객체라 갈래 안에서만 건다
            return writeText();
        }();
        if ( bWritten == false )
            SW_LOG_WARNING_ID( "UserSettings.FailedWriteUserSettings", "Failed to write user settings '%#'", _path.str() );
        return bWritten;
    }

    // ------------------------------------------------------------------------------
    // 서브시스템
    // ------------------------------------------------------------------------------
    UserSettingsSubsystem::UserSettingsSubsystem()
        : _schema{}
        , _registry{}
        , _engineHandlers{}
        , _valueTable{}
        , _userFile{}
        , _confirm{}
        , _onEvent{}
        , _bStartupApplied{ SW_FALSE }
        , _listStartupSchemaPath{}
        , _listScenarioBaseline{}
    {
    }

    UserSettingsSubsystem::~UserSettingsSubsystem() = default;

    void UserSettingsSubsystem::initialize( const UserSettingsTargets& targets )
    {
        _engineHandlers.initialize( targets, _registry );
    }

    void UserSettingsSubsystem::shutdown()
    {
        _engineHandlers.shutdown();
        _registry.clear();
        _schema.clear();
        _valueTable.clear();
        _userFile = {};
        _confirm  = {};
        _onEvent.removeAll();
        _bStartupApplied = SW_FALSE;
    }

    Subscription UserSettingsSubsystem::addKeyBindingInputMap( InputMap& inputMap )
    {
        if ( _engineHandlers.addBindingInputMap( inputMap ) == false )
            return {}; // 이미 더했다 — 먼저 받은 구독이 쥔다
        // 이 맵의 액션을 고치는 설정은 맵이 없던 기동 적용에서 건너뛰었다 — 지금 확정 값을 넣는다.
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            const UserSettingDef& def = listSetting[settingIndex];
            if ( def._type == UserSettingType::KeyBinding && inputMap.getDef().hasAction( def._action ) )
                (void)applyToTarget( settingIndex, _valueTable.getCommitted( settingIndex ), true ); // 못 넣은 키는 핸들러가 경고한다 — 값은 저장된 그대로다
        }
        return _subscriptionTarget.makeSubscription( &inputMap );
    }

    void UserSettingsSubsystem::releaseKeyBindingInputMap( const InputMap* pInputMap )
    {
        _engineHandlers.removeBindingInputMap( *pInputMap ); // 주소로만 찾는다 — 역참조하지 않는다
    }

    // ------------------------------------------------------------------------------
    // 1) 스키마
    // ------------------------------------------------------------------------------
    bool UserSettingsSubsystem::loadSchema( const AssetID& assetID )
    {
        ScopedRollback<UserSettingsSchema> rollback{ _schema };
        if ( appendSchema( _schema.loadFromAsset( assetID ) ) == false )
            return false;
        rollback.commit();
        return true;
    }

    bool UserSettingsSubsystem::appendSchema( bool bLoaded )
    {
        if ( bLoaded == false || _schema.validate( _registry, getTargets()._pGlobalVariableManager ) == false )
            return false;

        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( size_t settingIndex = _valueTable.getCount(); settingIndex < listSetting.size(); ++settingIndex )
        {
            _valueTable.append( listSetting[settingIndex]._defaultValue );
        }
        // 품질 번들의 기본 프리셋이 묶인 설정의 기본값이다. 두 곳에 적은 기본값이 어긋나 첫 화면이 Custom 이 되는 일이 없게 한다.
        for ( const ScalabilityGroupDef& group : _schema.getScalabilityGroups() )
        {
            const optional<uint32> groupFound = findIndex( group._settingID );
            if ( groupFound.has_value() )
                applyPresetDefaults( group, hashed_string( _valueTable.getDefault( *groupFound ) ) );
        }
        // 뒤에 덧붙인 `<Override>` 가 범위를 좁히면 앞서 만든 값(프리셋이 넣은 것 포함)도 그 안으로 옮긴다.
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            string normalized;
            if ( UserSettingsSchema::normalizeValue( listSetting[settingIndex], _valueTable.getDefault( settingIndex ), normalized ) == UserSettingSetResult::Clamped )
                _valueTable.setDefault( settingIndex, normalized );
            if ( UserSettingsSchema::normalizeValue( listSetting[settingIndex], _valueTable.getCommitted( settingIndex ), normalized ) == UserSettingSetResult::Clamped )
                _valueTable.setCommitted( settingIndex, normalized );
        }
        return true;
    }

    template <typename Func>
    bool UserSettingsSubsystem::visitPresetMembers( const ScalabilityPresetDef& preset, Func&& func ) const
    {
        bool bAllMatched = true;
        for ( const ScalabilityPresetValue& value : preset._listValue )
        {
            const optional<uint32> memberFound = findIndex( value._settingID );
            string                 normalized;
            const bool             bValid = memberFound.has_value() && UserSettingsSchema::normalizeValue( _schema.getSettings()[*memberFound], value._value, normalized ) != UserSettingSetResult::Rejected;
            if ( bValid == false || func( *memberFound, normalized ) == false )
                bAllMatched = false;
        }
        return bAllMatched;
    }

    void UserSettingsSubsystem::applyPresetDefaults( const ScalabilityGroupDef& group, const hashed_string& presetName )
    {
        const ScalabilityPresetDef* const pPreset = VectorUtil::findBy<&ScalabilityPresetDef::_name>( group._listPreset, presetName );
        if ( pPreset == nullptr )
            return;
        (void)visitPresetMembers( *pPreset, [this]( uint32 memberIndex, const string& normalized )
        {
            _valueTable.setDefault( memberIndex, normalized );
            return true;
        } );
    }

    bool UserSettingsSubsystem::setGameDefault( const hashed_string& settingID, string_view value )
    {
        const optional<uint32> settingFound = findIndex( settingID );
        if ( settingFound.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UserSettings.GameDefaultUnknownSetting", "game default for an unknown setting '%#'", settingID.c_str() );
            return false;
        }
        const uint32 settingIndex = *settingFound;
        string       normalized;
        if ( UserSettingsSchema::normalizeValue( _schema.getSettings()[settingIndex], value, normalized ) != UserSettingSetResult::Accepted )
        {
            SW_LOG_ERROR_ID( "UserSettings.GameDefaultNotValid", "game default '%#' for '%#' is not a valid value", value, settingID.c_str() );
            return false;
        }
        _valueTable.setDefault( settingIndex, normalized );

        const ScalabilityGroupDef* pGroup = _schema.findScalabilityGroupOf( settingID );
        if ( pGroup != nullptr && pGroup->_settingID == settingID )
            applyPresetDefaults( *pGroup, hashed_string( normalized ) );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 2) 사용자 파일
    // ------------------------------------------------------------------------------
    bool UserSettingsSubsystem::loadUserFile()
    {
        const optional<string> text = _userFile.readText();
        if ( text.has_value() == false )
            return false;
        const UserSettingsFileReadResult result = loadUserFromDetachedText( *text, _userFile._path.str() );
        if ( result == UserSettingsFileReadResult::Read )
            return true;
        _userFile.moveAside( result );
        return false;
    }

    UserSettingsFileReadResult UserSettingsSubsystem::loadUserFromDetachedText( string_view jsonText, string_view sourceName )
    {
        vector<UserSettingsFileEntry>    listEntry;
        const UserSettingsFileReadResult readResult = _userFile.parse( jsonText, sourceName, _schema, listEntry );
        if ( readResult != UserSettingsFileReadResult::Read )
            return readResult;

        _valueTable.resetToDefaults();
        _confirm = {};
        vector<uint8> listInFile( _valueTable.getCount(), 0 ); // 파일에 적혀 있던 설정 — 번들에 새로 묶인 설정을 가린다
        for ( const UserSettingsFileEntry& entry : listEntry )
        {
            const optional<uint32> settingFound = findIndex( hashed_string( entry._key ) );
            if ( settingFound.has_value() == false )
                continue; // `UserFile::parse` 가 스키마에 있는 줄만 준다
            const uint32               settingIndex = *settingFound;
            string                     normalized;
            const UserSettingSetResult result = UserSettingsSchema::normalizeValue( _schema.getSettings()[settingIndex], entry._value, normalized );
            if ( result == UserSettingSetResult::Rejected )
            {
                SW_LOG_WARNING_ID( "UserSettings.ValueInvalid", "User settings '%#': '%#' has an invalid value '%#' - using the default", sourceName, entry._key, entry._value );
                continue;
            }
            if ( result == UserSettingSetResult::Clamped )
                SW_LOG_WARNING_ID( "UserSettings.ValueOutOfRange", "User settings '%#': '%#' = '%#' is out of range - using '%#'", sourceName, entry._key, entry._value, normalized );
            _valueTable.setCommitted( settingIndex, normalized );
            listInFile[settingIndex] = 1;
        }
        for ( const ScalabilityGroupDef& group : _schema.getScalabilityGroups() )
        {
            // 판이 오른 뒤 번들에 새로 묶인 설정(`graphics.renderQuality`)은 옛 파일에 없다. 파일의 번들 값이 프리셋이면 그때 묶인 설정이 모두 그 프리셋이었으므로
            // 빠진 설정도 그 프리셋 값을 따른다 — 기본값으로 두면 번들이 Custom 으로 떨어진다. 새 파일에서는 생기지 않는다(프리셋과 다른 값은 기본값이 아니라 적힌다).
            const optional<uint32> groupFound = findIndex( group._settingID );
            if ( groupFound.has_value() && listInFile[*groupFound] != 0 )
                fillMissingFromPreset( group, hashed_string( _valueTable.getCommitted( *groupFound ) ), listInFile );
            refreshScalabilityGroup( group, true );
        }

        broadcast( {}, UserSettingEventType::Loaded );
        return UserSettingsFileReadResult::Read;
    }

    bool UserSettingsSubsystem::saveIfPathSet() const
    {
        if ( _userFile._path.empty() )
            return false;
        const vector<UserSettingDef>&             listSetting = _schema.getSettings();
        vector<UserSettingsFileEntry::WriteEntry> listEntry;
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            const string* const pHeldValue = _confirm.findHeldValue( settingIndex );
            const string&       value      = pHeldValue != nullptr ? *pHeldValue : _valueTable.getCommitted( settingIndex );
            if ( value != _valueTable.getDefault( settingIndex ) )
                listEntry.push_back( UserSettingsFileEntry::WriteEntry{ listSetting[settingIndex], value } );
        }
        return _userFile.write( _schema, listEntry );
    }

    // ------------------------------------------------------------------------------
    // 3) 기동
    // ------------------------------------------------------------------------------
    hashed_string UserSettingsSubsystem::detectScalabilityPreset( const HardwareDetectionResult& probe ) const
    {
        const vector<ScalabilityGroupDef>& listGroup = _schema.getScalabilityGroups();
        if ( listGroup.empty() )
            return {};
        for ( const ScalabilityAutoDetectRule& rule : listGroup.front()._listAutoDetectRule )
        {
            if ( rule.matches( probe ) )
                return rule._preset;
        }
        return listGroup.front()._autoDetectFallback;
    }

    bool UserSettingsSubsystem::applyAutoDetectedPreset( const HardwareDetectionResult& probe )
    {
        const hashed_string presetName = detectScalabilityPreset( probe );
        if ( presetName.empty() )
            return false;
        const ScalabilityGroupDef& group      = _schema.getScalabilityGroups().front();
        const optional<uint32>     groupFound = findIndex( group._settingID );
        if ( groupFound.has_value() == false )
            return false;
        _valueTable.setCommitted( *groupFound, string( presetName.c_str() ) );
        applyScalabilityPreset( group, presetName, true );
        SW_LOG_INFO_ID( "UserSettings.GraphicsPresetPickedLogical", "Graphics preset '%#' picked for %# logical cores, %# MB memory and %# MB video memory (%#)", presetName.c_str(), probe._logicalCoreCount,
                        probe._systemMemoryMb, probe._gpuMemoryMb, probe._gpuName.empty() ? "unknown GPU" : probe._gpuName.c_str() );
        return true;
    }

    void UserSettingsSubsystem::reapplyAll()
    {
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            // 다음 실행에 반영되는 값은 기동 때 한 번만 바뀐다. 게임을 다시 만들 때(핫 리로드)의 다시 적용은 기동 때 넣은 값을 지킨다.
            const bool bKeepStartupValue = _bStartupApplied && listSetting[settingIndex]._applyTiming == UserSettingApplyTiming::NeedsRestart;
            if ( bKeepStartupValue == false )
                _valueTable.captureStartup( settingIndex );
            (void)applyToTarget( settingIndex, _valueTable.getStartup( settingIndex ), true ); // 대상이 없는 설정(이 실행에 없는 변수나 핸들러)은 건너뛴다. 값은 저장된 그대로다
        }
        _bStartupApplied = SW_TRUE;
    }

    // ------------------------------------------------------------------------------
    // 4) 메뉴 UI 바인딩
    // ------------------------------------------------------------------------------
    void UserSettingsSubsystem::collectSettings( const hashed_string& categoryID, vector<const UserSettingDef*>& outListSetting ) const
    {
        outListSetting.clear();
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < static_cast<uint32>( listSetting.size() ); ++settingIndex )
        {
            const bool bShown = isAvailableAt( settingIndex ) && _schema.isHidden( listSetting[settingIndex]._id ) == false;
            if ( bShown && listSetting[settingIndex]._category == categoryID )
                outListSetting.push_back( &listSetting[settingIndex] );
        }
    }

    string_view UserSettingsSubsystem::getValue( const hashed_string& settingID ) const
    {
        const optional<uint32> settingIndex = findIndex( settingID );
        return settingIndex.has_value() ? string_view( _valueTable.getEffective( *settingIndex ) ) : string_view{};
    }

    string_view UserSettingsSubsystem::getAppliedValue( const hashed_string& settingID ) const
    {
        const optional<uint32> settingIndex = findIndex( settingID );
        return settingIndex.has_value() ? string_view( _valueTable.getCommitted( *settingIndex ) ) : string_view{};
    }

    bool UserSettingsSubsystem::getBoolValue( const SettingKey<bool>& key ) const
    {
        bool                        bValue{ false };
        [[maybe_unused]] const bool bParsed = StringUtil::tryParseBool( getKeyValue( key._settingID, key._settingIndex ), bValue );
        SW_ASSERT( bParsed ); // 값은 `normalizeValue` 를 거쳐 들어왔다 — 실패는 정규화의 결함이다
        return bValue;
    }

    int32 UserSettingsSubsystem::getIntValue( const SettingKey<int32>& key ) const
    {
        int32                       value{ 0 };
        [[maybe_unused]] const bool bParsed = StringUtil::parseInt( getKeyValue( key._settingID, key._settingIndex ), value );
        SW_ASSERT( bParsed ); // 값은 `normalizeValue` 가 범위 안의 정수로 맞춰 넣었다
        return value;
    }

    float32 UserSettingsSubsystem::getFloatValue( const SettingKey<float32>& key ) const
    {
        float32                     value{ 0.0f };
        [[maybe_unused]] const bool bParsed = StringUtil::parseFloat( getKeyValue( key._settingID, key._settingIndex ), value );
        SW_ASSERT( bParsed ); // 값은 `normalizeValue` 가 수로 맞춰 넣었다
        return value;
    }

    void UserSettingsSubsystem::collectChoices( const hashed_string& settingID, vector<UserSettingOption>& outListChoice ) const
    {
        outListChoice.clear();
        const UserSettingDef* pDef = findSetting( settingID );
        if ( pDef == nullptr )
            return;
        collectChoicesOf( *pDef, outListChoice );
    }

    void UserSettingsSubsystem::collectChoicesOf( const UserSettingDef& def, vector<UserSettingOption>& outListChoice ) const
    {
        outListChoice.clear();
        if ( def._optionProvider.empty() )
        {
            outListChoice = def._listChoice;
            return;
        }
        (void)_registry.collectChoices( def._optionProvider, outListChoice ); // 공급자가 없거나 비면 아래 고정 선택지가 채운다
        if ( def._listChoice.empty() )
            return;
        if ( outListChoice.empty() )
        {
            outListChoice = def._listChoice;
            return;
        }
        const optional<uint32> settingFound = findIndex( def._id );
        if ( settingFound.has_value() == false )
            return;
        const string* arrValue[] = { &_valueTable.getDefault( *settingFound ), &_valueTable.getEffective( *settingFound ) };
        for ( const string* pValue : arrValue )
        {
            const bool bListed = pValue->empty() || UserSettingOption::find( outListChoice, *pValue ) != nullptr;
            if ( bListed == false )
            {
                UserSettingOption option;
                option._value = *pValue;
                outListChoice.push_back( option );
            }
        }
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingValue( const hashed_string& settingID, string_view value )
    {
        const optional<uint32> settingFound = findIndex( settingID );
        if ( settingFound.has_value() == false )
            return UserSettingSetResult::Unknown;
        const uint32 settingIndex = *settingFound;
        if ( isEnabledAt( settingIndex ) == false )
            return UserSettingSetResult::Disabled;

        string                     normalized;
        const UserSettingSetResult checked = normalizeForSetting( settingIndex, value, normalized );
        if ( UserSettingsSchema::isTaken( checked ) == false )
            return checked;
        const UserSettingSetResult normalizeResult = checked == UserSettingSetResult::Clamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;

        const UserSettingSetResult result = setPendingAt( settingIndex, normalized, normalizeResult );
        if ( result == UserSettingSetResult::Unchanged )
            return result;

        // 품질 번들: 프리셋을 고르면 묶인 설정이 따라가고, 묶인 설정을 바꾸면 번들이 프리셋 이름이나 Custom 이 된다.
        const ScalabilityGroupDef* pGroup = _schema.findScalabilityGroupOf( settingID );
        if ( pGroup != nullptr && pGroup->_settingID == settingID )
            applyScalabilityPreset( *pGroup, hashed_string( normalized ), false );
        else if ( pGroup != nullptr )
            refreshScalabilityGroup( *pGroup, false );
        return result;
    }

    UserSettingSetResult UserSettingsSubsystem::normalizeForSetting( uint32 settingIndex, string_view value, string& outNormalized ) const
    {
        const UserSettingDef&      def             = _schema.getSettings()[settingIndex];
        const UserSettingSetResult normalizeResult = UserSettingsSchema::normalizeValue( def, value, outNormalized );
        if ( normalizeResult == UserSettingSetResult::Rejected )
            return UserSettingSetResult::Rejected;

        // 공급자 열거형은 지금 공급자가 주는 선택지와 대조한다(공급자가 아직 비었으면, 곧 언어 팩을 읽기 전이면 형식만 본다).
        const bool bCheckProviderOption = def._type == UserSettingType::Enum && def._optionProvider.empty() == false && outNormalized.empty() == false;
        if ( bCheckProviderOption )
        {
            vector<UserSettingOption> listChoice;
            collectChoicesOf( def, listChoice );
            const UserSettingOption* const pOption = UserSettingOption::find( listChoice, outNormalized );
            if ( pOption != nullptr )
                outNormalized = pOption->_value;
            else if ( listChoice.empty() == false )
                return UserSettingSetResult::Rejected;
        }
        if ( def._type == UserSettingType::KeyBinding )
        {
            SettingBindingConflict conflict;
            if ( tryGetBindingConflict( def._id, outNormalized, conflict ) )
                return UserSettingSetResult::Conflict;
        }
        return normalizeResult; // Rejected 는 위에서 돌아갔다 — Accepted 나 Clamped 다
    }

    UserSettingSetResult UserSettingsSubsystem::applyValue( const hashed_string& settingID, string_view value )
    {
        const optional<uint32> settingFound = findIndex( settingID );
        if ( settingFound.has_value() == false )
            return UserSettingSetResult::Unknown;
        const uint32 settingIndex = *settingFound;
        if ( isEnabledAt( settingIndex ) == false )
            return UserSettingSetResult::Disabled;
        if ( _schema.findScalabilityGroupOf( settingID ) != nullptr )
        {
            SW_LOG_ERROR_ID( "UserSettings.ApplyValueInBundle", "User setting '%#' is in a quality bundle - applyValue does not take it (use setPendingValue + applyPending)", settingID.c_str() );
            return UserSettingSetResult::Rejected;
        }
        string                     normalized;
        const UserSettingSetResult checked = normalizeForSetting( settingIndex, value, normalized );
        if ( UserSettingsSchema::isTaken( checked ) == false )
            return checked;

        const UserSettingDef& def        = _schema.getSettings()[settingIndex];
        const bool            bPreviewed = _valueTable.discardPending( settingIndex ) && def._applyTiming == UserSettingApplyTiming::Immediate; // 이 설정의 보류만 버린다 — 다른 설정의 보류 · 확인 대기는 메뉴의 것이다
        if ( _valueTable.getCommitted( settingIndex ) == normalized )
        {
            if ( bPreviewed )
                (void)applyToTarget( settingIndex, normalized, false ); // 미리 본 다른 값을 확정 값으로 되돌린다
            return UserSettingSetResult::Unchanged;
        }
        _valueTable.setCommitted( settingIndex, normalized );
        if ( def._applyTiming != UserSettingApplyTiming::NeedsRestart && applyToTarget( settingIndex, normalized, false ) == false )
            SW_LOG_WARNING_ID( "UserSettings.TargetRejected", "User setting '%#' = '%#' was rejected by its target '%#'", def._id.c_str(), normalized.c_str(), def._targetName.c_str() );
        broadcast( def._id, UserSettingEventType::Applied );
        (void)saveIfPathSet(); // 경로가 없으면 저장하지 않는 실행이며, 쓰기 실패는 UserFile::write 가 경고로 남긴다
        return checked;
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingBoolValue( const hashed_string& settingID, bool bValue )
    {
        return setPendingValue( settingID, bValue ? "true" : "false" );
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingIntValue( const hashed_string& settingID, int32 value )
    {
        utf8 arrBuffer[constant::buffer::kMax32]{};
        StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, value );
        return setPendingValue( settingID, arrBuffer );
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingFloatValue( const hashed_string& settingID, float32 value )
    {
        utf8 arrBuffer[constant::buffer::kMax64]{};
        StringUtil::formatNumber( arrBuffer, constant::buffer::kMax64, value );
        return setPendingValue( settingID, arrBuffer );
    }

    bool UserSettingsSubsystem::isPending( const hashed_string& settingID ) const
    {
        const optional<uint32> settingIndex = findIndex( settingID );
        return settingIndex.has_value() && _valueTable.isPending( *settingIndex );
    }

    bool UserSettingsSubsystem::hasPendingChanges() const
    {
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            if ( _valueTable.isPending( settingIndex ) )
                return true;
        }
        return false;
    }

    bool UserSettingsSubsystem::isSettingEnabled( const hashed_string& settingID ) const
    {
        const optional<uint32> settingIndex = findIndex( settingID );
        return settingIndex.has_value() && isEnabledAt( *settingIndex );
    }

    // ------------------------------------------------------------------------------
    // 5) 적용, 되돌리기, 확인
    // ------------------------------------------------------------------------------
    UserSettingsSubsystem::ApplyResult UserSettingsSubsystem::applyPending()
    {
        ApplyResult                   result;
        const vector<UserSettingDef>& listSetting     = _schema.getSettings();
        Duration                      confirmDuration = Duration::zero();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            if ( _valueTable.isPending( settingIndex ) == false )
                continue;
            const UserSettingDef& def      = listSetting[settingIndex];
            const bool            bChanged = _valueTable.getEffective( settingIndex ) != _valueTable.getCommitted( settingIndex );
            if ( bChanged && def._confirm > Duration::zero() )
            {
                _confirm.hold( settingIndex, _valueTable.getCommitted( settingIndex ) );
                confirmDuration = confirmDuration > def._confirm ? confirmDuration : def._confirm;
            }
            _valueTable.commitPending( settingIndex );
            const string& committedValue = _valueTable.getCommitted( settingIndex );

            if ( def._applyTiming == UserSettingApplyTiming::NeedsRestart )
            {
                result._bNeedsRestart = result._bNeedsRestart || committedValue != _valueTable.getStartup( settingIndex );
                continue;
            }
            // `Immediate` 는 보류 때 이미 넣었다. 다시 넣어도 같은 값이라 나머지와 한 길로 둔다(핸들러는 같은 값을 다시 받아도 된다).
            if ( applyToTarget( settingIndex, committedValue, false ) )
            {
                ++result._appliedCount;
            }
            else
            {
                // 대상이 거절한 값은 저장은 되지만 지금 실행에는 반영되지 않았다. 어느 설정인지 남긴다(메뉴와 에디터는 개수만 받는다).
                ++result._failedCount;
                SW_LOG_WARNING_ID( "UserSettings.TargetRejected", "User setting '%#' = '%#' was rejected by its target '%#'", def._id.c_str(), committedValue.c_str(), def._targetName.c_str() );
            }
            broadcast( def._id, UserSettingEventType::Applied );
        }

        if ( confirmDuration > Duration::zero() )
        {
            _confirm.start( confirmDuration );
            result._bAwaitingConfirm = true;
            broadcast( {}, UserSettingEventType::ConfirmStarted );
        }
        result._bSaved = saveIfPathSet();
        return result;
    }

    void UserSettingsSubsystem::revertPending()
    {
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            if ( _valueTable.isPending( settingIndex ) == false )
                continue;
            if ( _valueTable.discardPending( settingIndex ) && listSetting[settingIndex]._applyTiming == UserSettingApplyTiming::Immediate )
                (void)applyToTarget( settingIndex, _valueTable.getCommitted( settingIndex ), false ); // 미리 보기를 되돌린다. 대상이 없는 설정은 건너뛴다
            broadcast( listSetting[settingIndex]._id, UserSettingEventType::Reverted );
        }
    }

    void UserSettingsSubsystem::resetCategoryToDefaults( const hashed_string& categoryID )
    {
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            if ( listSetting[settingIndex]._category != categoryID || isAvailableAt( settingIndex ) == false )
                continue;
            // 키 바인딩은 겹침 검사를 건너뛴다. 모두 기본으로 돌아가면 기본 맵끼리는 겹치지 않는다.
            (void)setPendingAt( settingIndex, _valueTable.getDefault( settingIndex ), UserSettingSetResult::Accepted );
        }
        for ( const ScalabilityGroupDef& group : _schema.getScalabilityGroups() )
        {
            refreshScalabilityGroup( group, false );
        }
    }

    void UserSettingsSubsystem::confirmChanges()
    {
        if ( _confirm.isActive() == false )
            return;
        _confirm = {};
        (void)saveIfPathSet(); // 경로가 없으면 저장하지 않는 실행이며, 쓰기 실패는 UserFile::write 가 경고로 남긴다
        broadcast( {}, UserSettingEventType::Confirmed );
    }

    void UserSettingsSubsystem::revertChangesNow()
    {
        if ( _confirm.isActive() )
            revertUnconfirmedChanges();
    }

    void UserSettingsSubsystem::update( RealSeconds deltaTime )
    {
        if ( _confirm.update( deltaTime ) )
            revertUnconfirmedChanges();
    }

    void UserSettingsSubsystem::revertUnconfirmedChanges()
    {
        for ( const ConfirmCountdown::HeldValue& held : _confirm.release() )
        {
            _valueTable.setCommitted( held._settingIndex, held._value );
            (void)applyToTarget( held._settingIndex, held._value, false ); // 확인 전 값으로 되돌린다. 대상이 없는 설정은 건너뛴다
        }
        SW_LOG_INFO_ID( "UserSettings.DisplayChangeNotConfirmed", "Display change was not confirmed - reverted" );
        (void)saveIfPathSet(); // 경로가 없으면 저장하지 않는 실행이며, 쓰기 실패는 UserFile::write 가 경고로 남긴다
        broadcast( {}, UserSettingEventType::ConfirmTimedOut );
    }

    void UserSettingsSubsystem::captureScenarioBaseline()
    {
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        _listScenarioBaseline.clear();
        _listScenarioBaseline.reserve( _valueTable.getCount() );
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            _listScenarioBaseline.push_back( ScalabilityPresetValue{ listSetting[settingIndex]._id, _valueTable.getCommitted( settingIndex ) } );
        }
    }

    uint32 UserSettingsSubsystem::restoreScenarioBaseline()
    {
        if ( _listScenarioBaseline.empty() )
            return 0;
        const vector<UserSettingDef>&             listSetting   = _schema.getSettings();
        const vector<ConfirmCountdown::HeldValue> listHeld      = _confirm.release();
        uint32                                    restoredCount = 0;
        // 기준은 설정 id 로 찾는다. 기준 뒤에 더해진 설정(게임 모듈이 더 읽었다)은 기준이 없어 그대로 둔다.
        for ( const ScalabilityPresetValue& baseline : _listScenarioBaseline )
        {
            const optional<uint32> settingFound = findIndex( baseline._settingID );
            if ( settingFound.has_value() == false )
                continue;
            const uint32 settingIndex = *settingFound;
            const bool   bUnconfirmed = VectorUtil::findBy<&ConfirmCountdown::HeldValue::_settingIndex>( listHeld, settingIndex ) != nullptr;
            const bool   bInTarget    = _valueTable.discardPending( settingIndex ) || bUnconfirmed; // 보류한 `Immediate` 값은 이미 대상에 들어가 있다
            if ( _valueTable.getCommitted( settingIndex ) == baseline._value && bInTarget == false )
                continue;
            _valueTable.setCommitted( settingIndex, baseline._value );
            const UserSettingDef& def = listSetting[settingIndex];
            if ( def._applyTiming != UserSettingApplyTiming::NeedsRestart )
                (void)applyToTarget( settingIndex, baseline._value, def._targetType == UserSettingTargetType::GlobalVariable ); // 대상이 없는 설정은 건너뛴다
            broadcast( def._id, UserSettingEventType::Applied );
            ++restoredCount;
        }
        return restoredCount;
    }

    bool UserSettingsSubsystem::isRestartRequired() const
    {
        const vector<UserSettingDef>& listSetting = _schema.getSettings();
        for ( uint32 settingIndex = 0; settingIndex < _valueTable.getCount(); ++settingIndex )
        {
            const bool bRestartSetting = listSetting[settingIndex]._applyTiming == UserSettingApplyTiming::NeedsRestart;
            if ( bRestartSetting && _valueTable.getCommitted( settingIndex ) != _valueTable.getStartup( settingIndex ) )
                return true;
        }
        return false;
    }

    // ------------------------------------------------------------------------------
    // 6) 키 바인딩
    // ------------------------------------------------------------------------------
    bool UserSettingsSubsystem::tryGetBindingConflict( const hashed_string& settingID, string_view slotText, SettingBindingConflict& outConflict ) const
    {
        const optional<uint32> settingFound = findIndex( settingID );
        if ( settingFound.has_value() == false )
            return false;
        const uint32                  settingIndex = *settingFound;
        const vector<UserSettingDef>& listSetting  = _schema.getSettings();
        const UserSettingDef&         def          = listSetting[settingIndex];
        if ( def._type != UserSettingType::KeyBinding )
            return false;

        InputKey   slot;
        InputMap*  pInputMap = _engineHandlers.findBindingInputMap( def._action );
        const bool bHasSlot  = slotText.empty() ? ( pInputMap != nullptr && pInputMap->getDef().tryGetDefaultRebindSlot( def._action, def._binding, slot ) )
                                                : InputKey::tryParse( slotText, slot );
        if ( bHasSlot == false )
            return false;

        const hashed_string context = findBindingContext( settingIndex );
        for ( uint32 otherIndex = 0; otherIndex < static_cast<uint32>( listSetting.size() ); ++otherIndex )
        {
            const UserSettingDef& other = listSetting[otherIndex];
            if ( otherIndex == settingIndex || other._type != UserSettingType::KeyBinding )
                continue;
            InputKey otherSlot;
            if ( isSameBindingContext( settingIndex, otherIndex ) == false || tryGetEffectiveSlot( otherIndex, otherSlot ) == false )
                continue;
            if ( otherSlot == slot )
            {
                outConflict._settingID = other._id;
                outConflict._action    = other._action;
                return true;
            }
        }

        // 스키마가 다루지 않는 액션(메뉴에 없는 바인딩)과도 겹치면 안 된다. 스키마가 다루는 액션은 위에서 보류 값으로 봤다.
        string conflictingAction;
        if ( pInputMap == nullptr || pInputMap->hasBindingConflict( slot, context, conflictingAction ) == false )
            return false;
        const hashed_string conflictingName( conflictingAction );
        if ( conflictingName == def._action )
            return false;
        for ( const UserSettingDef& other : listSetting )
        {
            if ( other._type == UserSettingType::KeyBinding && other._action == conflictingName )
                return false;
        }
        outConflict._settingID = {};
        outConflict._action    = conflictingName;
        return true;
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingBinding( const hashed_string& settingID, string_view slotText, UserSettingBindingPolicy policy )
    {
        const optional<uint32> settingFound = findIndex( settingID );
        if ( settingFound.has_value() == false )
            return UserSettingSetResult::Unknown;
        const uint32 settingIndex = *settingFound;
        if ( _schema.getSettings()[settingIndex]._type != UserSettingType::KeyBinding )
            return UserSettingSetResult::Rejected;

        SettingBindingConflict conflict;
        if ( tryGetBindingConflict( settingID, slotText, conflict ) == false )
            return setPendingValue( settingID, slotText );
        if ( policy == UserSettingBindingPolicy::Reject || conflict._settingID.empty() )
            return UserSettingSetResult::Conflict;

        // 맞바꾸기: 겹친 설정이 이 설정의 지금 키를 받는다. 기본 키(빈 값)면 입력 맵에서 실제 키를 읽어 적는다.
        InputKey currentSlot;
        string   currentText;
        if ( tryGetEffectiveSlot( settingIndex, currentSlot ) )
            currentText = InputKey::toText( currentSlot );
        string normalized;
        if ( UserSettingsSchema::normalizeValue( _schema.getSettings()[settingIndex], slotText, normalized ) == UserSettingSetResult::Rejected )
            return UserSettingSetResult::Rejected;
        (void)setPendingAt( findIndex( conflict._settingID ).value(), currentText, UserSettingSetResult::Accepted ); // tryGetBindingConflict 가 스키마에서 찾은 설정이다
        return setPendingAt( settingIndex, normalized, UserSettingSetResult::Accepted );
    }

    string UserSettingsSubsystem::getBindingGlyph( const hashed_string& settingID, InputGlyphStyle style ) const
    {
        const optional<uint32> settingIndex = findIndex( settingID );
        InputKey               slot;
        if ( settingIndex.has_value() == false || tryGetEffectiveSlot( *settingIndex, slot ) == false )
            return "[ ? ]";
        return InputGlyphResolver::makeSlotGlyph( slot, style );
    }

    // ------------------------------------------------------------------------------
    // 7) 통보와 모듈
    // ------------------------------------------------------------------------------
    Subscription UserSettingsSubsystem::registerEventListener( const UserSettingEventListener& listener )
    {
        return _onEvent.add( listener );
    }

    void UserSettingsSubsystem::applyDisplayRequest( IEngineRenderer* pEngineRenderer, GenericWindow& window )
    {
        DisplaySettingsRequest request;
        if ( _engineHandlers.consumeDisplayRequest( request ) == false )
            return;
        RHI* const pRHI = pEngineRenderer != nullptr ? pEngineRenderer->findRHI() : nullptr;
        if ( pRHI == nullptr || pRHI->hasDevice() == false )
            return;

        // 렌더 스레드가 지난 프레임을 그리는 중일 수 있다 — 스왑체인 · present 값을 바꾸기 전에 비운다(Engine::onMainWindowResize 와 같은 규칙).
        pEngineRenderer->waitRenderThreadIdle( RHIWaitIdleReason::Resize );

        if ( pRHI->getDevice().isVSyncEnabled() != request._bVSync )
        {
            pRHI->setVSync( request._bVSync ); // 서 있는 장치와 다음에 세울 장치(백엔드 교체)에 함께 간다
            SW_LOG_INFO_ID( "UserSettings.VSync", "VSync %#", request._bVSync ? "on" : "off" );
        }

        // 창 크기가 바뀌면 창이 대기 크기를 적고, 다음 프레임 시작의 `GenericWindow::applyPendingResize` 에서 Engine::onMainWindowResize 가 스왑체인을 맞춘다.
        const bool bSameMode = window.getDisplayMode() == request._mode;
        const bool bSameSize = window.getWidth() == request._width && window.getHeight() == request._height;
        const bool bNoChange = bSameMode && ( bSameSize || request._mode != WindowDisplayMode::Windowed );
        if ( bNoChange == false && window.setDisplayMode( request._mode, request._width, request._height ) == false )
            SW_LOG_WARNING_ID( "UserSettings.PlatformCannotChangeWindow", "This platform cannot change the window mode" );
    }

    // ------------------------------------------------------------------------------
    // 내부
    // ------------------------------------------------------------------------------
    optional<uint32> UserSettingsSubsystem::findIndex( const hashed_string& settingID ) const
    {
        // 스키마에 있어도 상태가 아직 따라오지 않은 설정(appendSchema 도중)은 없는 것이다.
        optional<uint32> settingIndex = _schema.findSettingIndex( settingID );
        if ( settingIndex.has_value() == false || *settingIndex >= _valueTable.getCount() )
            return nullopt;
        return settingIndex;
    }

    optional<uint32> UserSettingsSubsystem::resolveKeyIndex( const hashed_string& settingID, UserSettingType expectedType ) const
    {
        optional<uint32> settingIndex = findIndex( settingID );
        if ( settingIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UserSettings.KeyUnresolved", "User setting '%#' is not in the schema", settingID.c_str() );
            return nullopt;
        }
        const UserSettingType actualType = _schema.getSettings()[*settingIndex]._type;
        if ( actualType != expectedType )
        {
            SW_LOG_ERROR_ID( "UserSettings.KeyUnresolved", "User setting '%#' is '%#', not '%#'", settingID.c_str(), EnumNameCache::getEnumName( actualType ),
                             EnumNameCache::getEnumName( expectedType ) );
            return nullopt;
        }
        return settingIndex;
    }

    const string& UserSettingsSubsystem::getKeyValue( [[maybe_unused]] const hashed_string& settingID, uint32 settingIndex ) const
    {
        // 핸들은 이 관리자의 스키마에서 풀렸다. 스키마를 비우고(`shutdown`) 다시 읽었는데 옛 핸들을 쓰면 다른 설정을 읽게 된다.
        SW_ASSERT( settingIndex < _valueTable.getCount() && _schema.getSettings()[settingIndex]._id == settingID );
        return _valueTable.getEffective( settingIndex );
    }

    bool UserSettingsSubsystem::isAvailableAt( uint32 settingIndex ) const
    {
        return _schema.getSettings()[settingIndex].isOnPlatform( UserSettingsSchema::getCurrentPlatform() );
    }

    bool UserSettingsSubsystem::isEnabledAt( uint32 settingIndex ) const
    {
        if ( isAvailableAt( settingIndex ) == false )
            return false;
        for ( const UserSettingCondition& condition : _schema.getSettings()[settingIndex]._listEnabledCondition )
        {
            const optional<uint32> otherFound = findIndex( condition._settingID );
            if ( otherFound.has_value() == false )
                return false;
            const uint32 otherIndex = *otherFound;
            const bool   bEqual     = StringUtil::equals( _valueTable.getEffective( otherIndex ), condition._value );
            const bool   bSatisfied = condition._bNotEqual ? bEqual == false : bEqual;
            if ( bSatisfied == false )
                return false;
        }
        return true;
    }

    bool UserSettingsSubsystem::applyToTarget( uint32 settingIndex, const string& value, bool bStartup )
    {
        if ( isAvailableAt( settingIndex ) == false )
            return true;
        const UserSettingDef&                                      def = _schema.getSettings()[settingIndex];
        const UserSettingsSchema::SettingTargetTraits::ApplyParams params{ def, value, getTargets()._pGlobalVariableManager, getTargets()._pCommandLine, _registry, bStartup,
                                                                           value == _valueTable.getDefault( settingIndex ) };
        return UserSettingsSchema::getTargetTraits( def._targetType )._pApply( params );
    }

    UserSettingSetResult UserSettingsSubsystem::setPendingAt( uint32 settingIndex, const string& normalized, UserSettingSetResult normalizeResult )
    {
        if ( _valueTable.getEffective( settingIndex ) == normalized )
            return UserSettingSetResult::Unchanged;

        const UserSettingDef& def = _schema.getSettings()[settingIndex];
        _valueTable.setPending( settingIndex, normalized );
        if ( def._applyTiming == UserSettingApplyTiming::Immediate )
            (void)applyToTarget( settingIndex, normalized, false ); // 즉시 미리 본다. 대상이 없는 설정은 건너뛰고, 확정(commit)이 결과를 다시 확인한다
        broadcast( def._id, UserSettingEventType::PendingChanged );
        return normalizeResult == UserSettingSetResult::Clamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;
    }

    void UserSettingsSubsystem::refreshScalabilityGroup( const ScalabilityGroupDef& group, bool bCommitted )
    {
        const optional<uint32> groupFound = findIndex( group._settingID );
        if ( groupFound.has_value() == false )
            return;
        const uint32 groupIndex = *groupFound;

        string matchedPreset = group._customValue;
        for ( const ScalabilityPresetDef& preset : group._listPreset )
        {
            const bool bMatches = visitPresetMembers( preset, [this, bCommitted]( uint32 memberIndex, const string& normalized )
            { return ( bCommitted ? _valueTable.getCommitted( memberIndex ) : _valueTable.getEffective( memberIndex ) ) == normalized; } );
            if ( bMatches )
            {
                matchedPreset = preset._name.c_str();
                break;
            }
        }

        if ( bCommitted )
            _valueTable.setCommitted( groupIndex, matchedPreset );
        else
            (void)setPendingAt( groupIndex, matchedPreset, UserSettingSetResult::Accepted );
    }

    void UserSettingsSubsystem::fillMissingFromPreset( const ScalabilityGroupDef& group, const hashed_string& presetName, const vector<uint8>& listInFile )
    {
        const ScalabilityPresetDef* const pPreset = VectorUtil::findBy<&ScalabilityPresetDef::_name>( group._listPreset, presetName );
        if ( pPreset == nullptr )
            return;
        (void)visitPresetMembers( *pPreset, [this, &listInFile]( uint32 memberIndex, const string& normalized )
        {
            if ( listInFile[memberIndex] == 0 ) // 파일에 없던 새 설정만 채운다
                _valueTable.setCommitted( memberIndex, normalized );
            return true;
        } );
    }

    void UserSettingsSubsystem::applyScalabilityPreset( const ScalabilityGroupDef& group, const hashed_string& presetName, bool bCommitted )
    {
        const ScalabilityPresetDef* const pPreset = VectorUtil::findBy<&ScalabilityPresetDef::_name>( group._listPreset, presetName );
        if ( pPreset == nullptr )
            return; // "custom" 은 프리셋이 없다. 묶인 설정은 그대로 둔다.
        (void)visitPresetMembers( *pPreset, [this, bCommitted]( uint32 memberIndex, const string& normalized )
        {
            if ( bCommitted )
                _valueTable.setCommitted( memberIndex, normalized );
            else
                (void)setPendingAt( memberIndex, normalized, UserSettingSetResult::Accepted );
            return true;
        } );
    }

    bool UserSettingsSubsystem::tryGetEffectiveSlot( uint32 settingIndex, InputKey& outSlot ) const
    {
        const UserSettingDef& def   = _schema.getSettings()[settingIndex];
        const string&         value = _valueTable.getEffective( settingIndex );
        if ( value.empty() == false )
            return InputKey::tryParse( value, outSlot );
        const InputMap* pInputMap = _engineHandlers.findBindingInputMap( def._action );
        return pInputMap != nullptr && pInputMap->getDef().tryGetDefaultRebindSlot( def._action, def._binding, outSlot );
    }

    hashed_string UserSettingsSubsystem::findBindingContext( uint32 settingIndex ) const
    {
        const UserSettingDef& def = _schema.getSettings()[settingIndex];
        if ( def._context.empty() == false )
            return def._context;
        const InputMap* pInputMap = _engineHandlers.findBindingInputMap( def._action );
        if ( pInputMap == nullptr )
            return {};
        const optional<uint32> bindIndex = pInputMap->getDef().findBindingIndex( def._action, def._binding );
        return bindIndex.has_value() ? pInputMap->getDef().findBindingLayer( def._action, *bindIndex ) : hashed_string{};
    }

    bool UserSettingsSubsystem::isSameBindingContext( uint32 settingIndexA, uint32 settingIndexB ) const
    {
        const hashed_string contextA = findBindingContext( settingIndexA );
        const hashed_string contextB = findBindingContext( settingIndexB );
        if ( contextA == contextB )
            return true;
        const UserSettingDef& defA = _schema.getSettings()[settingIndexA];
        const UserSettingDef& defB = _schema.getSettings()[settingIndexB];
        if ( defA._context.empty() == false || defB._context.empty() == false )
            return false; // 스키마가 문맥을 적었으면 그 이름이 전부다
        // 묶음의 레이어는 파일의 겹침을 나눌 뿐 게임에서 함께 켜져 있다 — 다른 레이어여도 한 번 눌러 둘 다 돈다.
        const InputMap* pInputMap = _engineHandlers.findBindingInputMap( defA._action );
        return pInputMap != nullptr && pInputMap == _engineHandlers.findBindingInputMap( defB._action ) && pInputMap->getLayerStack().canLayersFireTogether( contextA, contextB, pInputMap->getDef() );
    }

    void UserSettingsSubsystem::broadcast( const hashed_string& settingID, UserSettingEventType type )
    {
        UserSettingEvent event;
        event._settingID = settingID;
        event._type      = type;
        _onEvent.broadcast( event );
    }

    SubsystemInitResult UserSettingsSubsystem::initializeSubsystem()
    {
        UserSettingsTargets targets;
        targets._pGlobalVariableManager = &engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
        targets._pCommandLine           = &engine::EngineScopeUtil::getSubsystem<CommandLine>();
        targets._pInputMap              = &engine::EngineScopeUtil::getSubsystem<InputSubsystem>().getInputMap();
        targets._pLocalizationManager   = &engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>();
        initialize( targets );

        const PackEngineSettings& packSettings = engine::EngineScopeUtil::getSubsystem<PackEngineSettings>();
        if ( loadSchema( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._userSettingsSchema.get() } ) && packSettings._userSettingsSchema.isSet() )
        {
            if ( loadSchema( AssetID{ packSettings._userSettingsSchema.get() } ) == false )
                SW_LOG_ERROR_ID( "UserSettings.GameUserSettingsSchema", "Game user settings schema '%#' is not loaded", packSettings._userSettingsSchema.c_str() );
        }
        const EngineDefaultAssets& defaultAssets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        for ( DataPath EngineDefaultAssets::* pSchemaField : _listStartupSchemaPath )
        {
            const DataPath& schemaPath = defaultAssets.*pSchemaField;
            if ( loadSchema( AssetID{ schemaPath.get() } ) == false )
                SW_LOG_ERROR_ID( "UserSettings.UserSettingsSchemaNot", "User settings schema '%#' is not loaded", schemaPath.c_str() );
        }
        for ( const auto& [settingID, value] : packSettings._mapUserSettingDefault )
        {
            (void)setGameDefault( hashed_string( settingID ), value );
        }

        // 사양으로 품질 프리셋을 고르는 것은 사람이 처음 켠 실행만이다. 무인 실행(-unattended · -scenario)은 기계마다 다른 프리셋을 고르면 같은 시나리오의
        // 그림 · 시야 거리가 기계에 따라 달라진다(약한 GPU 의 low 가 지형 원경을 잘라 칠하기 비교가 0 이 됐다). 스키마 기본값 그대로 둔다 — 시나리오가
        // 품질을 보려면 <Launch> 로 정한다.
        const CommandLine& commandLine   = *targets._pCommandLine;
        const bool         bAutomatedRun = commandLine.isAutomatedRun();
        // 사용자 폴더의 파일이다(세이브 게임과 별개). 무인 실행은 그 PC 사용자의 파일을 읽지도 쓰지도 않는다 — 실행 뿌리(`ProcessRoots::_run`) 아래 빈 파일 자리를 쓴다.
        // 예전에는 띄우는 쪽이 파일 자리를 빠뜨리면 사람의 설정이 그림을 바꾸고, 시나리오가 바꾼 값이 사람의 파일에 남았다.
        // 기동 확장이 자리를 이미 정했으면(개발 도구의 `-gv_userSettingsFile` — 실행 짝 · 순서 시나리오가 파일을 이어 쓴다) 그 자리다.
        if ( _userFile._path.empty() )
        {
            const string gameName = engine::EngineScopeUtil::getSubsystem<GameConfig>()._gameName;
            // 실행 뿌리는 부모가 여러 자식에게 같은 폴더를 줄 수 있어 프로세스마다 새 폴더를 잡는다(`reserveUniquePath`). 남은 폴더는 실행 산출물로 정리된다(`_outputCleanup`).
            if ( bAutomatedRun )
            {
                const AbsolutePath basePath = ProcessRoots::get()._run.join( "usersettings" );
                setUserFilePath( FileUtil::reserveUniquePath( basePath, {}, FileEntryType::Folder ).join( UserSettingsFileContent::kFileName ) );
            }
            else
            {
                setUserFilePath( makeDefaultUserFilePath( gameName ) );
            }
        }
        if ( loadUserFile() == false && bAutomatedRun == false )
            (void)applyAutoDetectedPreset( HardwareDetectionResult::detect() ); // 맞는 프리셋이 없으면 기본값 그대로다
        reapplyAll();
        // 무인 실행(시나리오 체인)은 이 값이 단계마다의 시작 값이다 — 앞 단계가 바꾼 설정은 단계 되돌리기가 여기로 되돌린다.
        if ( bAutomatedRun )
            captureScenarioBaseline();
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> UserSettingsSubsystem::getSubsystemDependencies() const
    {
        // 오디오는 이 뒤에 서지 않는다 — 오디오가 스스로 앞에 선다고 적는다(`AudioSubsystem::getSubsystemDependents`, 서버는 오디오를 짓지 않는다).
        static constexpr const utf8* kArrDependency[] = { InputSubsystem::kSubsystemName, AssetManager::kSubsystemName, PackEngineSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SW_ENGINE_SUBSYSTEM( UserSettingsSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
