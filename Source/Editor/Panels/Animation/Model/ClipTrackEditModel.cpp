#include "pch.h"

#include "Editor/Panels/Animation/Model/ClipTrackEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Asset/ModelImport/ModelImportAnimation.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Animation/AnimationSet.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct ClipTrackEditModelInternal
        {
            /// @brief 곁 데이터 파일 글의 들여쓰기(칸)입니다 — 손으로 적은 기존 파일과 같다.
            static constexpr int32 kTextIndent = 2;
            /// @brief 알림 끝 · 키 시각이 클립 길이를 넘는지 볼 때의 여유(초)입니다 — 끝에 맞춘 끌기가 float32 덧셈 한 번의 오차로 거절되지 않게 한다.
            static constexpr float32 kLengthTolerance = MathUtil::kLooseEpsilon;

            /**
             * @brief 클립 줄 @p content 를 객체 @p clip 에 적습니다. 키 이름은 임포터의 읽기(`ModelImportAnimation::readClipData`)와 같다 — 알림 칸은 `AnimationNotifyEvent` 의 속성 이름이다.
             * @details 수는 반올림하지 않는다(`StringUtil::toWrittenDouble`). 자릿수를 줄이면 서로 다른 두 키의 시각이 파일에서 같아져 임포트의 순증가 검사가 진다. 한 부모에 항목을 더하면 앞서 받은 형제 핸들이 무효다(`JSONValue` 머리말) — 하나를 받아 다 채운 뒤 다음 것을 받는다.
             */
            static void writeEntry( const JSONValue& clip, const ClipTrackContent& content )
            {
                clip.setObject();
                if ( content._loopMode.has_value() )
                    clip.set( "loopMode" ).setString( getEnumName( *content._loopMode ) );
                if ( content._listNotify.empty() == false )
                {
                    const JSONValue notifies = clip.set( "notifies" );
                    notifies.setArray();
                    for ( const AnimationNotifyEvent& event : content._listNotify )
                    {
                        const JSONValue notify = notifies.pushBack();
                        notify.setObject();
                        notify.set( "name" ).setString( event._name.view() );
                        notify.set( "time" ).setFloat( StringUtil::toWrittenDouble( event._time ) );
                        if ( event._duration > Duration::zero() )
                            notify.set( "duration" ).setFloat( StringUtil::toWrittenDouble( event._duration.toSecondsFloat32() ) );
                    }
                }
                if ( content._listCurve.empty() )
                    return;
                const JSONValue curves = clip.set( "curves" );
                curves.setObject();
                for ( const AnimationClipCurve& curve : content._listCurve )
                {
                    const JSONValue curveValue = curves.set( curve._name.view() );
                    curveValue.setObject();
                    const JSONValue keys = curveValue.set( "keys" );
                    keys.setArray();
                    for ( const AnimationClipCurveKey& key : curve._listKey )
                    {
                        const JSONValue keyValue = keys.pushBack();
                        keyValue.setObject();
                        keyValue.set( "time" ).setFloat( StringUtil::toWrittenDouble( key._time ) );
                        keyValue.set( "value" ).setFloat( StringUtil::toWrittenDouble( key._value ) );
                    }
                }
            }

            /** @brief 클립 줄 하나의 한 줄 글입니다(저장한 값 · 되돌리기 단계의 바이트 셈). */
            static string makeEntryText( const ClipTrackContent& content )
            {
                JSONDocument document;
                writeEntry( document.makeObject(), content );
                return document.getRoot().describe();
            }

            static ClipTrackContent makeContent( const ModelImportAnimation::ClipExtra& extra )
            {
                ClipTrackContent content;
                content._listNotify = extra._listNotify;
                content._listCurve  = extra._listCurve;
                content._loopMode   = extra._loopMode;
                return content;
            }

            /** @brief 적을 것이 없는 줄이면 true 입니다(파일에 빈 객체를 남기지 않는다). */
            static bool isEmptyContent( const ClipTrackContent& content )
            {
                const bool bNoTracks = content._listNotify.empty() && content._listCurve.empty();
                return bNoTracks && content._loopMode.has_value() == false;
            }
        };
    } // namespace

    ClipTrackEditModel::ClipTrackEditModel( CommandStack& stack, InteractionDelegate readInteraction )
        : _content{}
        , _state{ stack, ClipTrackEditModelInternal::makeEntryText( ClipTrackContent{} ) }
        , _sourcePath{}
        , _sourceID{}
        , _animationSetID{}
        , _clipPath{}
        , _clipName{}
        , _status{}
        , _clipLength{}
        , _resolveSerial{}
        , _importSerial{}
        , _importedNotifyCount{ 0 }
        , _selectedNotify{ kNoSelection }
        , _selectedCurve{ kNoSelection }
        , _selectedKey{ kNoSelection }
        , _bResolvePending{ SW_FALSE }
        , _bAwaitingImport{ SW_FALSE }
        , _bNoDataFile{ SW_FALSE }
    {
        _state.bindMeasured( SW_DELEGATE_LAMBDA( CaptureDelegate, [this]()
        { return _content; } ),
                             SW_DELEGATE_LAMBDA( ApplyDelegate, [this]( const ClipTrackContent& snapshot )
        {
            _content = snapshot;
            return true;
        } ),
                             SW_DELEGATE_LAMBDA( MeasureDelegate, []( const ClipTrackContent& snapshot )
        { return static_cast<uint64>( ClipTrackEditModelInternal::makeEntryText( snapshot ).size() ); } ),
                             std::move( readInteraction ) );
    }

    template <typename TMutate>
    void ClipTrackEditModel::commitEdit( string_view label, TMutate&& mutate )
    {
        (void)_state.getEditRecorder().edit( label, [&mutate]()
        {
            mutate();
            return true;
        } );
    }

    void ClipTrackEditModel::close()
    {
        _content = ClipTrackContent{};
        _state.reset( ClipTrackEditModelInternal::makeEntryText( _content ) );
        _sourcePath = AbsolutePath{};
        _sourceID.clear();
        _animationSetID.clear();
        _clipPath.clear();
        _clipName.clear();
        _status.clear();
        _clipLength = Duration::zero();
        _resolveSerial.reset();
        _importSerial.reset();
        _importedNotifyCount = 0;
        _selectedNotify      = kNoSelection;
        _selectedCurve       = kNoSelection;
        _selectedKey         = kNoSelection;
        _bResolvePending     = SW_FALSE;
        _bAwaitingImport     = SW_FALSE;
        _bNoDataFile         = SW_FALSE;
    }

    void ClipTrackEditModel::openClip( AssetWriter& writer, string_view clipPath )
    {
        close();
        _clipPath                                   = clipPath;
        const shared_ptr<const AnimationClip> pClip = SharedAssetCache<AnimationClip>::acquire( clipPath ).snapshot();
        if ( pClip == nullptr )
        {
            _status = SW_LOCTEXT( "EdClipTrack", "ClipUnreadable", "The clip could not be read - its notifies and curves cannot be edited" );
            return;
        }
        _clipName            = pClip->getName().c_str();
        _clipLength          = pClip->getDuration();
        _importedNotifyCount = static_cast<uint32>( pClip->getNotifyTrack().getEvents().size() );
        _bResolvePending     = SW_TRUE;
        update( writer );
    }

    void ClipTrackEditModel::update( AssetWriter& writer )
    {
        if ( _bResolvePending == SW_FALSE )
            return;
        const AssetHotReloadSubsystem* const pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
        // 색인이 마지막 콘텐츠 변경을 아직 반영하지 않았으면 기다린다 — 지금 "없다" 로 적어 두면 색인이 따라온 뒤에도 다시 찾지 않는다.
        if ( pHotReload == nullptr || pHotReload->isReferenceIndexCurrent() == false )
        {
            _status = SW_LOCTEXT( "EdClipTrack", "IndexScanning", "Looking for the source model of this clip..." );
            return;
        }
        const uint64 serial = pHotReload->getContentChangeSerial();
        if ( _resolveSerial.has_value() && *_resolveSerial == serial )
            return; // 지난번에 찾지 못한 뒤 콘텐츠가 그대로다
        _resolveSerial = serial;
        if ( openFromReferenceIndex( writer ) )
            _bResolvePending = SW_FALSE;
    }

    bool ClipTrackEditModel::openFromReferenceIndex( AssetWriter& writer )
    {
        const AssetHotReloadSubsystem& hotReload = editor::getSubsystem<AssetHotReloadSubsystem>();
        const AssetPaths&              paths     = editor::getSubsystem<AssetPaths>();
        const AssetIdentityRules&      rules     = getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::findHostSubsystems() ).getIdentityRules();
        vector<EditorAssetReference>   listReference;
        hotReload.getReferenceIndex().findReferrers( _clipPath, listReference );
        const string clipName = _clipName; // `openSource` 가 `_clipName` 을 다시 쓴다 — 그 버퍼를 가리키는 글을 넘기지 않는다
        for ( const EditorAssetReference& reference : listReference )
        {
            // 임포트가 쓴 셋만 원본이 있다. 손으로 쓴 셋(`set` 으로 빌린 줄)은 원본을 내지 않는다.
            if ( StringUtil::endsWith( reference._referrerPath, AnimationSet::kExtension ) == false )
                continue;
            const string sourceID = rules.findImportedSource( paths.getRootFolderPath(), reference._referrerPath );
            if ( sourceID.empty() )
                continue;
            const optional<DiskPath> diskPath = paths.toDiskPath( sourceID );
            if ( diskPath.has_value() == false )
                continue;
            const expected<void> opened = openSource( writer, FileUtil::toDiskPath( diskPath->str() ), clipName, _clipLength );
            if ( opened.has_value() == false )
            {
                SW_LOG_WARNING_ID( "ClipTrackEditModel.ClipDataNotOpened", "Clip tracks cannot edit '%#': %#", sourceID, opened.error() );
                _status = SW_LOCFORMAT( "EdClipTrack", "ClipDataUnreadable", "The clip data of {source} could not be read - see the log", TextArgumentList().addText( "source", sourceID ) );
                return false;
            }
            _sourceID       = sourceID;
            _animationSetID = reference._referrerPath;
            _status         = SW_LOCFORMAT( "EdClipTrack", "EditingSource", "Editing clip {clip} of {source}", TextArgumentList().addText( "clip", _clipName ).addText( "source", sourceID ) );
            return true;
        }
        _status = SW_LOCTEXT( "EdClipTrack", "NoSourceModel", "No imported model lists this clip - its notifies and curves cannot be edited" );
        return false;
    }

    expected<void> ClipTrackEditModel::openSource( AssetWriter& writer, const AbsolutePath& sourcePath, string_view clipName, Duration clipLength )
    {
        const bool bInvalidTarget = sourcePath.empty() || clipName.empty() || clipLength <= Duration::zero();
        if ( bInvalidTarget )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Clip data needs a source model, a clip name and a positive clip length", clipName } );
        // 기준은 읽기 바로 앞에 뜬다 — 참조 색인을 기다려 늦게 열어도 그 뒤에 바깥에서 바뀐 파일을 저장이 덮지 않는다. 읽는 사이에 바뀐 것은 첫 저장이 거절한다.
        const AbsolutePath clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
        const bool         bNoDataFile  = FileUtil::isRegularFile( clipDataPath ) == false;
        writer.acceptRead( AssetReadBaseline{ clipDataPath } );
        unordered_map<string, ModelImportAnimation::ClipExtra> mapExtra;
        if ( ModelImportAnimation::readClipData( sourcePath, mapExtra ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The clip data next to the source model could not be read", sourcePath.str() } );
        const auto itExtra = mapExtra.find( string( clipName ) );
        _content           = itExtra != mapExtra.end() ? ClipTrackEditModelInternal::makeContent( itExtra->second ) : ClipTrackContent{};
        _state.reset( ClipTrackEditModelInternal::makeEntryText( _content ) );
        _sourcePath     = sourcePath;
        _clipName       = clipName;
        _clipLength     = clipLength;
        _selectedNotify = kNoSelection;
        _selectedCurve  = kNoSelection;
        _selectedKey    = kNoSelection;
        _bNoDataFile    = bNoDataFile ? SW_TRUE : SW_FALSE;
        return {};
    }

    AbsolutePath ClipTrackEditModel::getClipDataPath() const
    {
        return isEditable() ? ModelImporter::makeClipDataPath( _sourcePath ) : AbsolutePath{};
    }

    expected<string> ClipTrackEditModel::makeClipDataText( const vector<ClipTrackEntry>& listEntry )
    {
        // JSON 문서는 대소문자를 가리지 않고 멤버를 찾는다 — 겹친 이름을 그대로 적으면 뒤 줄이 앞 줄을 말없이 비운다.
        vector<string_view> listName;
        listName.reserve( listEntry.size() );
        for ( const ClipTrackEntry& entry : listEntry )
        {
            listName.push_back( entry._name );
        }
        VectorUtil::sort( listName, []( string_view lhs, string_view rhs )
        { return StringUtil::compare( lhs, rhs, TextCase::IgnoreCase ) < 0; } );
        for ( size_t nameIndex = 1; nameIndex < listName.size(); ++nameIndex )
        {
            if ( StringUtil::compare( listName[nameIndex - 1], listName[nameIndex], TextCase::IgnoreCase ) == 0 )
                return unexpected( Error{ ErrorKind::AlreadyExists, "Two clips of the source model have the same name ignoring case - rename one in the model", listName[nameIndex] } );
        }

        JSONDocument    document;
        const JSONValue clips = document.makeObject().set( "clips" );
        clips.setObject();
        for ( const ClipTrackEntry& entry : listEntry )
        {
            ClipTrackEditModelInternal::writeEntry( clips.set( entry._name ), entry._content );
        }
        return document.dump( ClipTrackEditModelInternal::kTextIndent );
    }

    expected<void> ClipTrackEditModel::save( AssetWriter& writer )
    {
        expected<void> editable = validateEditable();
        if ( editable.has_value() == false )
            return editable;
        const AbsolutePath clipDataPath = getClipDataPath();
        // 열 때 없던 파일이 생겼다. 쓰기 문은 기준이 없는 자리를 새 파일로 보아 막지 않으므로 여기서 한 번 거절하고, 알린 내용을 기준으로 삼아 다시 저장하면 쓴다.
        const bool bCreatedOutside = _bNoDataFile == SW_TRUE && FileUtil::isRegularFile( clipDataPath );
        if ( bCreatedOutside )
        {
            _bNoDataFile = SW_FALSE;
            writer.acceptRead( AssetReadBaseline{ clipDataPath } );
            return unexpected( Error{ ErrorKind::AccessDenied, "Not saved - the clip data file was created after the clip was opened, save again to overwrite it", clipDataPath.str() } );
        }
        // 다른 클립의 줄은 지금 디스크의 것을 싣는다 — 연 뒤 바깥에서 고친 줄을 옛 사본으로 덮지 않는다.
        unordered_map<string, ModelImportAnimation::ClipExtra> mapExtra;
        if ( ModelImportAnimation::readClipData( _sourcePath, mapExtra ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The clip data on disk could not be read - fix it before saving", _sourcePath.str() } );
        vector<ClipTrackEntry> listEntry;
        listEntry.reserve( mapExtra.size() + 1 );
        for ( const auto& [name, extra] : mapExtra )
        {
            if ( name != _clipName )
                listEntry.push_back( ClipTrackEntry{ name, ClipTrackEditModelInternal::makeContent( extra ) } );
        }
        if ( ClipTrackEditModelInternal::isEmptyContent( _content ) == false )
            listEntry.push_back( ClipTrackEntry{ _clipName, _content } );
        // 읽은 표는 순서가 없다 — 이름순으로 적어 같은 내용이 같은 바이트가 되게 한다.
        VectorUtil::sort( listEntry, []( const ClipTrackEntry& lhs, const ClipTrackEntry& rhs )
        { return lhs._name < rhs._name; } );
        const expected<string> text = makeClipDataText( listEntry );
        if ( text.has_value() == false )
            return unexpected( text.error() );

        const AssetWriteResult written = writer.save( clipDataPath, [&text]( const AbsolutePath& writable )
        { return getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::findHostSubsystems() ).getIdentityRules().writeAssetText( writable, *text ); } );
        // 거절은 문이 경고로 알렸다 — 상태 줄이 쓰기 실패와 다른 까닭을 보이게 글을 나눈다.
        if ( written == AssetWriteResult::Refused )
            return unexpected( Error{ ErrorKind::AccessDenied, "Not saved - the clip data file is read-only or changed on disk", clipDataPath.str() } );
        if ( written == AssetWriteResult::Failed )
            return unexpected( Error{ ErrorKind::ExternalFailure, "The clip data file could not be written", clipDataPath.str() } );
        _bNoDataFile = SW_FALSE;
        _state.markSaved( ClipTrackEditModelInternal::makeEntryText( _content ) );

        // 곁 데이터는 원본의 임포트 입력이다 — 저장을 그 자리에서 알려 원본을 다시 임포트하게 한다(감시 사건을 기다리지 않는다).
        AssetHotReloadSubsystem* const pHotReload       = _sourceID.empty() ? nullptr : editor::findSubsystem<AssetHotReloadSubsystem>();
        const string                   clipDataID       = pHotReload != nullptr ? editor::getSubsystem<AssetPaths>().toAssetID( clipDataPath ) : string{};
        const bool                     bImportRequested = clipDataID.empty() == false;
        if ( bImportRequested )
        {
            pHotReload->applySavedAsset( clipDataID );
            _bAwaitingImport = SW_TRUE;
            _importSerial.reset();
        }
        _status = bImportRequested ? SW_LOCTEXT( "EdClipTrack", "SavedReimporting", "Saved - the source model is importing again" ) : SW_LOCTEXT( "EdClipTrack", "Saved", "Saved" );
        SW_LOG_INFO_ID( "ClipTrackEditModel.ClipDataSaved", "Clip data of '%#' saved to %#", _clipName, clipDataPath.str() );
        return {};
    }

    optional<string> ClipTrackEditModel::takeImportedClipPath()
    {
        // 저장 뒤 더 고쳤으면 기다린다 — 새 클립을 열면 그 편집을 버릴지 묻게 된다. 저장하면 다시 임포트하고, 되돌리면 이어서 연다.
        if ( _bAwaitingImport == SW_FALSE || isUnsaved() )
            return nullopt;
        const AssetHotReloadSubsystem* const pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
        if ( pHotReload == nullptr || pHotReload->isImportBusy() )
            return nullopt;
        // 임포트가 쓴 파일은 감시가 알린다 — 콘텐츠가 그대로인 동안은 셋을 다시 읽지 않는다(편집 없이 저장하면 같은 파일이라 다음 문서를 열 때까지 기다린다).
        const uint64 serial = pHotReload->getContentChangeSerial();
        if ( _importSerial.has_value() && *_importSerial == serial )
            return nullopt;
        _importSerial = serial;
        // 캐시가 쥔 셋은 임포트가 방금 다시 쓴 파일보다 낡을 수 있어 사본을 읽는다(`AnimationClip::loadCopyFromAsset` 과 같은 까닭).
        AnimationSet        set;
        const string* const pClipPath = set.loadCopyFromAsset( AssetID{ _animationSetID } ) ? set.findClipPath( hashed_string( _clipName ) ) : nullptr;
        if ( pClipPath == nullptr )
        {
            _status = SW_LOCTEXT( "EdClipTrack", "ReimportLostClip", "The source model was imported again but no longer lists this clip - see the log" );
            return nullopt;
        }
        if ( AssetPaths::normalizeAssetID( *pClipPath ) == AssetPaths::normalizeAssetID( _clipPath ) )
            return nullopt; // 아직 다시 임포트되지 않았거나 내용이 그대로라 같은 파일이다
        _bAwaitingImport = SW_FALSE;
        return *pClipPath;
    }

    expected<void> ClipTrackEditModel::setLoopMode( optional<LoopMode> loopMode )
    {
        expected<void> check = validateEditable();
        if ( check.has_value() == false )
            return check;
        if ( loopMode.has_value() && *loopMode == LoopMode::PingPong )
            return unexpected( Error{ ErrorKind::Unsupported, "A cooked clip keeps one loop bit - the loop mode must be Once or Loop" } );
        const bool bBothUnset = loopMode.has_value() == false && _content._loopMode.has_value() == false;
        const bool bSameValue = loopMode.has_value() && _content._loopMode.has_value() && *loopMode == *_content._loopMode;
        if ( bBothUnset || bSameValue )
            return {};
        commitEdit( "Set Clip Loop Mode", [this, loopMode]()
        { _content._loopMode = loopMode; } );
        return {};
    }

    expected<void> ClipTrackEditModel::addNotify( const hashed_string& name, float32 time )
    {
        expected<void> check = validateEditable().and_then( [this, time]()
        { return validateNotifySpan( time, Duration::zero() ); } );
        if ( check.has_value() == false )
            return check;
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Notify name is empty" } );
        commitEdit( "Add Notify", [this, &name, time]()
        {
            AnimationNotifyEvent event;
            event._name = name;
            event._time = time;
            _content._listNotify.push_back( event );
        } );
        _selectedNotify = static_cast<int32>( _content._listNotify.size() ) - 1;
        return {};
    }

    expected<void> ClipTrackEditModel::removeNotify( uint32 notifyIndex )
    {
        expected<void> check = validateNotifyIndex( notifyIndex );
        if ( check.has_value() == false )
            return check;
        commitEdit( "Remove Notify", [this, notifyIndex]()
        { VectorUtil::removeAt( _content._listNotify, notifyIndex ); } );
        _selectedNotify = kNoSelection; // 뒤 알림의 번호가 당겨진다
        return {};
    }

    expected<void> ClipTrackEditModel::setNotifyName( uint32 notifyIndex, const hashed_string& name )
    {
        expected<void> check = validateNotifyIndex( notifyIndex );
        if ( check.has_value() == false )
            return check;
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Notify name is empty" } );
        commitEdit( "Rename Notify", [this, notifyIndex, &name]()
        { _content._listNotify[notifyIndex]._name = name; } );
        return {};
    }

    expected<void> ClipTrackEditModel::setNotifySpan( uint32 notifyIndex, float32 time, Duration duration )
    {
        expected<void> check = validateNotifyIndex( notifyIndex ).and_then( [this, time, duration]()
        { return validateNotifySpan( time, duration ); } );
        if ( check.has_value() == false )
            return check;
        commitEdit( "Edit Notify Span", [this, notifyIndex, time, duration]()
        {
            _content._listNotify[notifyIndex]._time     = time;
            _content._listNotify[notifyIndex]._duration = duration;
        } );
        return {};
    }

    expected<void> ClipTrackEditModel::addCurve( const hashed_string& name )
    {
        expected<void> check = validateEditable();
        if ( check.has_value() == false )
            return check;
        if ( name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Curve name is empty" } );
        if ( VectorUtil::containsBy<&AnimationClipCurve::_name>( _content._listCurve, name ) )
            return unexpected( Error{ ErrorKind::AlreadyExists, "The clip data already has a curve of this name", name.view() } );
        commitEdit( "Add Curve", [this, &name]()
        {
            AnimationClipCurve curve;
            curve._name = name;
            _content._listCurve.push_back( curve );
        } );
        _selectedCurve = static_cast<int32>( _content._listCurve.size() ) - 1;
        _selectedKey   = kNoSelection;
        return {};
    }

    expected<void> ClipTrackEditModel::removeCurve( uint32 curveIndex )
    {
        expected<void> check = validateEditable();
        if ( check.has_value() == false )
            return check;
        if ( curveIndex >= _content._listCurve.size() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Curve index is out of range" } );
        commitEdit( "Remove Curve", [this, curveIndex]()
        { VectorUtil::removeAt( _content._listCurve, curveIndex ); } );
        _selectedCurve = kNoSelection; // 뒤 곡선의 번호가 당겨진다
        _selectedKey   = kNoSelection;
        return {};
    }

    expected<void> ClipTrackEditModel::addCurveKey( uint32 curveIndex, float32 time, float32 value )
    {
        expected<void> check = validateEditable();
        if ( check.has_value() == false )
            return check;
        if ( curveIndex >= _content._listCurve.size() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Curve index is out of range" } );
        const bool bValidKey = MathUtil::isFinite( value ) && MathUtil::isFinite( time ) && 0.0f <= time &&
                               time <= _clipLength.toSecondsFloat32() + ClipTrackEditModelInternal::kLengthTolerance;
        if ( bValidKey == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Curve key needs a finite value and a time within the clip" } );
        // 시각 오름차순 자리 — 임포터는 순증가만 받으므로 같은 시각의 키는 넣지 않는다.
        const vector<AnimationClipCurveKey>& listKey   = _content._listCurve[curveIndex]._listKey;
        const optional<uint32>               laterKey  = VectorUtil::findIndexIf<uint32>( listKey, [time]( const AnimationClipCurveKey& key )
        { return key._time >= time; } );
        const uint32                         insertAt  = laterKey.has_value() ? *laterKey : static_cast<uint32>( listKey.size() );
        const bool                           bSameTime = laterKey.has_value() && listKey[insertAt]._time == time;
        if ( bSameTime )
            return unexpected( Error{ ErrorKind::AlreadyExists, "The curve already has a key at this time" } );
        commitEdit( "Add Curve Key", [this, curveIndex, insertAt, time, value]()
        {
            vector<AnimationClipCurveKey>& listEdited = _content._listCurve[curveIndex]._listKey;
            listEdited.insert( listEdited.begin() + static_cast<ptrdiff_t>( insertAt ), AnimationClipCurveKey{ time, value } );
        } );
        _selectedCurve = static_cast<int32>( curveIndex );
        _selectedKey   = static_cast<int32>( insertAt );
        return {};
    }

    expected<void> ClipTrackEditModel::removeCurveKey( uint32 curveIndex, uint32 keyIndex )
    {
        expected<void> check = validateCurveKeyIndex( curveIndex, keyIndex );
        if ( check.has_value() == false )
            return check;
        commitEdit( "Remove Curve Key", [this, curveIndex, keyIndex]()
        { VectorUtil::removeAt( _content._listCurve[curveIndex]._listKey, keyIndex ); } );
        _selectedKey = kNoSelection; // 뒤 키의 번호가 당겨진다
        return {};
    }

    expected<void> ClipTrackEditModel::setCurveKey( uint32 curveIndex, uint32 keyIndex, float32 time, float32 value )
    {
        expected<void> check = validateCurveKeyIndex( curveIndex, keyIndex );
        if ( check.has_value() == false )
            return check;
        const vector<AnimationClipCurveKey>& listKey = _content._listCurve[curveIndex]._listKey;
        // 이웃 키 사이에만 머문다 — 순서를 바꾸면 고른 키의 번호와 임포터의 순증가 규칙이 함께 깨진다.
        const float32 lowerBound = keyIndex > 0 ? listKey[keyIndex - 1]._time : -MathUtil::kMaxFloat;
        const float32 upperBound = keyIndex + 1 < listKey.size() ? listKey[keyIndex + 1]._time : MathUtil::kMaxFloat;
        const bool    bInClip    = MathUtil::isFinite( time ) && 0.0f <= time && time <= _clipLength.toSecondsFloat32() + ClipTrackEditModelInternal::kLengthTolerance;
        const bool    bOrdered   = lowerBound < time && time < upperBound;
        const bool    bValidKey  = bInClip && bOrdered && MathUtil::isFinite( value );
        if ( bValidKey == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "Curve key needs a finite value and a time within the clip, between its neighbours" } );
        commitEdit( "Edit Curve Key", [this, curveIndex, keyIndex, time, value]()
        { _content._listCurve[curveIndex]._listKey[keyIndex] = AnimationClipCurveKey{ time, value }; } );
        return {};
    }

    void ClipTrackEditModel::selectNotify( int32 notifyIndex )
    {
        _selectedNotify = VectorUtil::isValidIndex( _content._listNotify, notifyIndex ) ? notifyIndex : kNoSelection;
        if ( _selectedNotify != kNoSelection )
            _selectedKey = kNoSelection; // 시간축에서 고른 것은 하나다(알림 또는 곡선 키)
    }

    void ClipTrackEditModel::selectCurveKey( int32 curveIndex, int32 keyIndex )
    {
        _selectedCurve = VectorUtil::isValidIndex( _content._listCurve, curveIndex ) ? curveIndex : kNoSelection;
        _selectedKey   = kNoSelection;
        if ( _selectedCurve == kNoSelection )
            return;
        if ( VectorUtil::isValidIndex( _content._listCurve[static_cast<size_t>( _selectedCurve )]._listKey, keyIndex ) )
        {
            _selectedKey    = keyIndex;
            _selectedNotify = kNoSelection;
        }
    }

    int32 ClipTrackEditModel::getSelectedNotify() const
    {
        return VectorUtil::isValidIndex( _content._listNotify, _selectedNotify ) ? _selectedNotify : kNoSelection;
    }

    int32 ClipTrackEditModel::getSelectedCurve() const
    {
        return VectorUtil::isValidIndex( _content._listCurve, _selectedCurve ) ? _selectedCurve : kNoSelection;
    }

    int32 ClipTrackEditModel::getSelectedKey() const
    {
        const int32 curveIndex = getSelectedCurve();
        if ( curveIndex == kNoSelection )
            return kNoSelection;
        return VectorUtil::isValidIndex( _content._listCurve[static_cast<size_t>( curveIndex )]._listKey, _selectedKey ) ? _selectedKey : kNoSelection;
    }

    expected<void> ClipTrackEditModel::validateEditable() const
    {
        if ( isEditable() )
            return {};
        return unexpected( Error{ ErrorKind::NotFound, "The clip has no source model whose clip data could be edited" } );
    }

    expected<void> ClipTrackEditModel::validateNotifyIndex( uint32 notifyIndex ) const
    {
        if ( isEditable() && notifyIndex < _content._listNotify.size() )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "Notify index is out of range" } );
    }

    expected<void> ClipTrackEditModel::validateNotifySpan( float32 time, Duration duration ) const
    {
        const float32 endTime  = time + duration.toSecondsFloat32();
        const bool    bStarted = MathUtil::isFinite( time ) && 0.0f <= time && duration >= Duration::zero();
        if ( bStarted && endTime <= _clipLength.toSecondsFloat32() + ClipTrackEditModelInternal::kLengthTolerance )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "Notify must start at 0 or later and end within the clip" } );
    }

    expected<void> ClipTrackEditModel::validateCurveKeyIndex( uint32 curveIndex, uint32 keyIndex ) const
    {
        const bool bCurve = isEditable() && curveIndex < _content._listCurve.size();
        if ( bCurve && keyIndex < _content._listCurve[curveIndex]._listKey.size() )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "Curve key index is out of range" } );
    }
} // namespace sw::editor
