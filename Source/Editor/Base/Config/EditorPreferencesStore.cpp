#include "pch.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"

#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Config/EditorAppearanceConfig.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorUserFile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorPreferencesStoreInternal
        {
            using PreferencesRegistry = NamedEntryRegistry<EditorPreferencesRegistration>;

            /** @brief @p pCurrent 가 기본과 다른 프로퍼티를 @p object 에 담습니다. 담은 수입니다. */
            static uint32 writeDifference( const JSONValue& object, const TypeInfo& type, const void* pCurrent, const void* pDefault )
            {
                uint32 writtenCount{ 0 };
                for ( const PropertyInfo& prop : type.getProperties() )
                {
                    if ( EditorPreferencesStore::isPropertyModified( prop, ObjectAddress{ pCurrent }, ObjectAddress{ pDefault } ) == false )
                        continue;
                    object.set( prop._name.c_str() ).setString( PropertySerializer::formatPropertyText( prop, ObjectAddress{ pCurrent }, SerializeContext::getDefault( SerializePurpose::Authoring ) ) );
                    ++writtenCount;
                }
                return writtenCount;
            }

            /** @brief @p filePath 를 @p document 로 읽었고 루트가 JSON 오브젝트이면 true 입니다. */
            static bool loadObjectFile( JSONDocument& document, const AbsolutePath& filePath )
            {
                return document.loadFromFile( filePath ) && document.getRoot().isObject();
            }

            /** @brief JSON 오브젝트 값을 인스턴스에 입힙니다. 모르는 키는 @p outListUnknownKey 에 담습니다. */
            static void applyObject( const JSONValue& object, const TypeInfo& type, void* pInstance, vector<string>& outListUnknownKey )
            {
                for ( const string& key : object.getMemberNames() )
                {
                    const PropertyInfo* pProperty = type.findProperty( hashed_string( key.c_str() ) );
                    if ( pProperty == nullptr )
                    {
                        outListUnknownKey.push_back( key );
                        continue;
                    }
                    const string text = object.get( key ).asString();
                    if ( PropertySerializer::applyPropertyText( *pProperty, MutableObjectAddress{ pInstance }, text, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == false )
                        SW_LOG_WARNING_ID( "EditorPreferences.EditorPreferenceCouldNot", "Editor preference %#.%# = '%#' could not be applied - kept the current value", type._name.c_str(), key.c_str(), text.c_str() );
                }
            }

            /**
             * @brief 파일 값을 입힌 섹션인지입니다. 기록은 항목 자신(`_bFileValueApplied`)이 든다 — 항목은 모듈이 올라올 때 새로 생겨 저절로 거짓이다. 메인 스레드만 씁니다.
             * @details 확장 모듈이 다시 올라오면 그 섹션의 값은 기본값이다. 아직 입히지 않은 섹션만 `loadNewSections` 가 읽어, 사용자가 바꾼 값을 두 번 덮지 않는다.
             */
            static bool isLoaded( const EditorPreferencesRegistration& registration ) { return registration._bFileValueApplied == SW_TRUE; }

            static void markLoaded( const EditorPreferencesRegistration& registration ) { registration._bFileValueApplied = SW_TRUE; }

            /** @brief 섹션 하나에 파일 루트의 값을 입히고 `_pfnOnChanged` 를 부릅니다. */
            static void applySection( const JSONValue& root, const string& sectionID, const EditorPreferencesRegistration& registration )
            {
                vector<string> listUnknownKey;
                applyObject( root.get( sectionID ), *registration._pfnGetType(), registration._pInstance, listUnknownKey );
                for ( const string& key : listUnknownKey )
                {
                    SW_LOG_WARNING_ID( "EditorPreferences.EditorPreferencesUnknownKey", "Editor preferences: unknown key '%#.%#' skipped", sectionID.c_str(), key.c_str() );
                }
                if ( registration._pfnOnChanged != nullptr )
                    registration._pfnOnChanged( registration );
            }
        };
    } // namespace

    EditorUserFileResult EditorPreferencesStore::loadAll( const AbsolutePath& filePath )
    {
        using PreferencesRegistry = EditorPreferencesStoreInternal::PreferencesRegistry;
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            if ( registration._pfnGetType() != nullptr )
                EditorPreferencesStoreInternal::markLoaded( registration );
        }
        if ( FileUtil::isRegularFile( filePath ) == false )
            return EditorUserFileResult::Missing;
        JSONDocument document;
        if ( EditorPreferencesStoreInternal::loadObjectFile( document, filePath ) == false )
        {
            // 깨진 사용자 파일은 치우고 새로 쓴다. 치우지 못했으면 그대로 두고 쓰지 않는다(saveAll 도 깨진 파일 앞에서 멈춘다).
            if ( EditorUserFile::quarantineCorruptFile( filePath, "not a JSON object" ) == false )
                return EditorUserFileResult::Failed;
            (void)saveAll( filePath ); // 실패는 saveAll 이 경고로 알린다
            return EditorUserFileResult::Recovered;
        }
        const JSONValue root = document.getRoot();
        for ( const string& sectionID : root.getMemberNames() )
        {
            const EditorPreferencesRegistration* pRegistration = EditorPreferencesStoreInternal::PreferencesRegistry::find( sectionID );
            if ( pRegistration == nullptr || pRegistration->_pfnGetType() == nullptr )
            {
                SW_LOG_WARNING_ID( "EditorPreferences.EditorPreferencesUnknownSection", "Editor preferences: unknown section '%#' skipped (its module may be off)", sectionID.c_str() );
                continue;
            }
            EditorPreferencesStoreInternal::applySection( root, sectionID, *pRegistration );
        }
        return EditorUserFileResult::Loaded;
    }

    uint32 EditorPreferencesStore::loadNewSections( const AbsolutePath& filePath )
    {
        using PreferencesRegistry = EditorPreferencesStoreInternal::PreferencesRegistry;
        vector<const EditorPreferencesRegistration*> listPending;
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            if ( registration._pfnGetType() == nullptr || EditorPreferencesStoreInternal::isLoaded( registration ) )
                continue;
            EditorPreferencesStoreInternal::markLoaded( registration );
            listPending.push_back( &registration );
        }
        if ( listPending.empty() || FileUtil::isRegularFile( filePath ) == false )
            return 0;
        JSONDocument document;
        if ( EditorPreferencesStoreInternal::loadObjectFile( document, filePath ) == false )
        {
            // 실행 중에 깨졌다 — 기동 때와 같은 한 경로로 치운다. 새 파일은 다음 saveAll 이 쓴다(지금 쓰면 saveAll 이 이 함수를 다시 부른다).
            (void)EditorUserFile::quarantineCorruptFile( filePath, "not a JSON object" ); // 못 옮겼으면 이유를 오류로 남겼다
            return 0;
        }
        const JSONValue root = document.getRoot();
        uint32          appliedCount{ 0 };
        for ( const EditorPreferencesRegistration* pRegistration : listPending )
        {
            const string sectionID{ pRegistration->_pID };
            if ( root.has( sectionID ) == false )
                continue;
            EditorPreferencesStoreInternal::applySection( root, sectionID, *pRegistration );
            ++appliedCount;
        }
        return appliedCount;
    }

    bool EditorPreferencesStore::hasNewSections()
    {
        using PreferencesRegistry = EditorPreferencesStoreInternal::PreferencesRegistry;
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            if ( registration._pfnGetType() != nullptr && EditorPreferencesStoreInternal::isLoaded( registration ) == false )
                return true;
        }
        return false;
    }

    bool EditorPreferencesStore::saveAll( const AbsolutePath& filePath )
    {
        // 다시 올라온 확장 모듈의 섹션은 아직 기본값이다. 그대로 쓰면 파일에 있던 그 섹션 값이 지워지므로 먼저 읽어 입힌다.
        (void)EditorPreferencesStore::loadNewSections( filePath ); // 입힌 수는 쓰지 않는다
        JSONDocument    document;
        const JSONValue root = document.makeObject();
        uint32          keyCount{ 0 };
        using PreferencesRegistry = EditorPreferencesStoreInternal::PreferencesRegistry;
        // 지금 등록되지 않은 섹션(먼저 내려간 모듈 — 모듈이 내려갈 때마다 저장한다)은 파일에 있던 그대로 둔다. 등록된 섹션만으로 새로 쓰면
        // 종료 중 앞서 내려간 모듈의 값이 지워져 다시 켜면 기본값이었다(테마 액센트 — statedir/savedstate).
        JSONDocument previous;
        const bool   bHasFile    = FileUtil::isRegularFile( filePath );
        const bool   bUnreadable = bHasFile && EditorPreferencesStoreInternal::loadObjectFile( previous, filePath ) == false;
        if ( bUnreadable )
        {
            // 깨진 파일을 새 글로 덮으면 사용자가 고친 값이 사라진다. 치울 수 있을 때만 새로 쓴다.
            if ( EditorUserFile::quarantineCorruptFile( filePath, "not a JSON object" ) == false )
            {
                SW_LOG_ERROR_ID( "EditorPreferences.NotOverwritten", "Editor preferences were not saved: %# is broken and could not be moved aside", string( filePath.str() ).c_str() );
                return false;
            }
        }
        else if ( bHasFile )
        {
            for ( const string& sectionID : previous.getRoot().getMemberNames() )
            {
                const EditorPreferencesRegistration* pRegistration = PreferencesRegistry::find( sectionID ); // 섹션마다 등록 목록을 훑지 않는다(`loadAll` 과 같은 찾기)
                const bool                           bRegistered   = pRegistration != nullptr && pRegistration->_pfnGetType() != nullptr;
                if ( bRegistered == false )
                    root.set( sectionID ).assignFrom( previous.getRoot().get( sectionID ) );
            }
        }
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            const TypeInfo*                      pType        = registration._pfnGetType();
            if ( pType == nullptr )
                continue;
            JSONDocument    sectionDocument;
            const JSONValue section      = sectionDocument.makeObject();
            const uint32    writtenCount = EditorPreferencesStoreInternal::writeDifference( section, *pType, registration._pInstance, registration._pDefault );
            if ( writtenCount == 0 )
                continue;
            root.set( registration._pID ).assignFrom( section );
            keyCount += writtenCount;
        }
        if ( document.saveToFile( filePath, 4 ) == false )
        {
            SW_LOG_WARNING_ID( "EditorPreferences.EditorPreferencesCouldNot", "Editor preferences could not be saved to %#", string( filePath.str() ).c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "EditorSettings.Saved", "Editor preferences saved: %# key(s) -> %#", keyCount, string( filePath.str() ).c_str() );
        return true;
    }

    void EditorPreferencesRegistration::onDetaching( const EditorPreferencesRegistration& registration )
    {
        if ( registration._pfnGetType() != nullptr )
            (void)EditorPreferencesStore::saveOpened(); // 실패는 saveAll 이 경고로 알린다
    }

    expected<string> EditorPreferencesStore::makeDifferenceJSON( const TypeInfo& type, const void* pCurrent, const void* pDefault )
    {
        JSONDocument    document;
        const JSONValue object = document.makeObject();
        (void)EditorPreferencesStoreInternal::writeDifference( object, type, pCurrent, pDefault ); // 수는 글에 그대로 드러난다
        return document.dump();
    }

    bool EditorPreferencesStore::applyJSON( const TypeInfo& type, void* pInstance, string_view jsonText, vector<string>& outListUnknownKey )
    {
        JSONDocument document;
        if ( document.parse( jsonText ) == false || document.getRoot().isObject() == false )
            return false;
        EditorPreferencesStoreInternal::applyObject( document.getRoot(), type, pInstance, outListUnknownKey );
        return true;
    }

    bool EditorPreferencesStore::isPropertyModified( const PropertyInfo& prop, const ObjectAddress current, const ObjectAddress defaultInstance )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        return PropertySerializer::canCarryProperty( prop, context ) && PropertySerializer::isPropertyValueEqual( prop, current, defaultInstance, context ) == false;
    }

    void EditorPreferencesStore::resetSection( const EditorPreferencesRegistration& registration )
    {
        const TypeInfo* pType = registration._pfnGetType();
        if ( pType == nullptr )
            return;
        void*                   pInstance = registration._pInstance;
        const void*             pDefault  = registration._pDefault;
        const SerializeContext& context   = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : pType->getProperties() )
        {
            if ( PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pInstance }, PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefault }, context ), context ) == false )
                SW_LOG_WARNING_ID( "EditorPreferences.ResetSectionCouldNot", "Reset Section could not restore %#.%#", pType->_name.c_str(), prop._name.c_str() );
        }
        if ( registration._pfnOnChanged != nullptr )
            registration._pfnOnChanged( registration );
    }

    uint32 EditorPreferencesStore::countSavedKeys( const AbsolutePath& filePath )
    {
        JSONDocument document;
        const bool   bUnreadablePreferencesFile = FileUtil::isRegularFile( filePath ) == false || EditorPreferencesStoreInternal::loadObjectFile( document, filePath ) == false;
        if ( bUnreadablePreferencesFile )
            return 0;
        uint32 keyCount{ 0 };
        for ( const string& sectionID : document.getRoot().getMemberNames() )
        {
            keyCount += static_cast<uint32>( document.getRoot().get( sectionID ).size() );
        }
        return keyCount;
    }

    AbsolutePath EditorPreferencesStore::getDefaultFilePath()
    {
        return EditorPaths::resolveEditorStateFile( kFileName );
    }

    bool EditorPreferencesStore::saveOpened()
    {
        // 선택 조회(②): 모듈이 내려가는 정적 해제 · 셸이 범위를 내린 뒤 · 셸 없는 테스트의 부름은 쓰지 않는다.
        const EditorPreferencesFile* const pPreferences = EditorSubsystem::findInEditorScope<EditorPreferencesFile>();
        return pPreferences == nullptr || pPreferences->save();
    }

    EditorPreferencesFile::EditorPreferencesFile()
        : _filePath{}
    {
    }

    EditorUserFileResult EditorPreferencesFile::open()
    {
        _filePath = EditorPreferencesStore::getDefaultFilePath();
        return EditorPreferencesStore::loadAll( _filePath );
    }

    bool EditorPreferencesFile::save() const
    {
        return _filePath.empty() || EditorPreferencesStore::saveAll( _filePath );
    }

    const EditorPreferencesRegistration& EditorPreferencesFile::getPreferencesRegistration( const TypeInfo* pType )
    {
        using PreferencesRegistry = EditorPreferencesStoreInternal::PreferencesRegistry;
        for ( uint32 index = 0; index < PreferencesRegistry::getCount(); ++index )
        {
            const EditorPreferencesRegistration& registration = PreferencesRegistry::getAt( index );
            if ( pType != nullptr && registration._pfnGetType() == pType )
                return registration;
        }
        // 등록되지 않은 섹션을 읽었다 - 그 모듈이 꺼져 있거나 EditorPreferencesAutoRegister 가 빠졌다. 기본값으로 대신하지 않고 모든 구성에서 이유를 남기고 멈춘다.
        FatalFormat::reportFatalError( "Editor preferences section for type '%#' is not registered (its module is off, or EditorPreferencesAutoRegister is missing)", pType != nullptr ? pType->_name.c_str() : "(null)" );
    }

    void EditorAppearanceConfig::saveToPreferences()
    {
        (void)EditorPreferencesStore::saveOpened(); // 실패는 saveAll 이 경고로 알린다
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorPreferencesRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
