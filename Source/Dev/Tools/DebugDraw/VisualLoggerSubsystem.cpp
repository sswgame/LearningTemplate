#include "pch.h"

#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 비주얼 로그 파일의 기록 하나입니다(`VisualLogEntry` 의 저장 꼴 — 자리 · 벡터 · 색은 수 배열이다). */
    REFLECT()
    struct VisualLogFileEntry
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint64 _frame{ 0 };
        PROPERTY( Required )
        uint64 _object{ 0 };
        PROPERTY( Required )
        hashed_string _category{};
        PROPERTY( Required )
        VisualLogShape _shape{ VisualLogShape::Text };
        PROPERTY()
        string _text{}; ///< 도형의 설명은 빌 수 있다
        PROPERTY( Required )
        float32 _radius{ 0.0f };
        PROPERTY( Required )
        float3 _position{};
        PROPERTY( Required )
        float3 _extent{};
        PROPERTY( Required )
        float4 _color{};

        [[nodiscard]] VisualLogEntry makeEntry() const
        {
            VisualLogEntry entry = VisualLogEntry::make( _object, _category, _shape, AbsolutePosition{ _position }, _extent, _radius, _color, _text );
            entry._frame         = _frame;
            return entry;
        }
    };

    /** @brief 비주얼 로그 파일(`*.vlog.json`)의 뿌리입니다(`VisualLoggerSubsystem::saveToFile` 이 쓴다). */
    REFLECT()
    struct VisualLogFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint32 _version{ 0 };
        PROPERTY( Required )
        uint64 _frame{ 0 }; ///< 다음에 적을 프레임
        PROPERTY( Name = "entries", Required )
        vector<VisualLogFileEntry> _entryList{};
    };

    namespace
    {
        void writeFloats( const JSONValue& parent, string_view key, const float32* pValue, uint32 count )
        {
            JSONValue array = parent.set( key );
            array.setArray();
            for ( uint32 index = 0; index < count; ++index )
            {
                array.pushBack().setFloat( static_cast<float64>( pValue[index] ) );
            }
        }

        bool matchesFilter( const VisualLogEntry& entry, uint64 objectID, const hashed_string& category )
        {
            const bool bObjectMismatch   = objectID != 0 && entry._objectID != objectID;
            const bool bCategoryMismatch = category.empty() == false && entry._category != category;
            return bObjectMismatch == false && bCategoryMismatch == false;
        }
    } // namespace

    /** @brief 기록을 켭니다. 개발 명령 · 도구의 켬 스위치는 전역 변수다 — 자동화 단계가 시작 값으로 되돌린다. */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_visualLogger, false, "비주얼 로그 기록을 켠다 (개발 명령 vlog 와 같다)" );

    VisualLoggerSubsystem::VisualLoggerSubsystem()
        : _mutex{}
        , _entryList{}
        , _frame{ 0 }
    {
    }

    void VisualLoggerSubsystem::setEnabled( bool bEnabled )
    {
        gv_visualLogger = bEnabled;
    }

    bool VisualLoggerSubsystem::isEnabled() const
    {
        return gv_visualLogger;
    }

    void VisualLoggerSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            clear(); // 기록은 게임이 끝난 뒤에 읽는다 — 다음 인스턴스가 시작할 때 비운다
    }

    const utf8* VisualLoggerSubsystem::findGameInstanceStateName() const
    {
        return getEntryCount() == 0 ? nullptr : "visual log entries";
    }

    void VisualLoggerSubsystem::endFrame()
    {
        ScopedLock<mutex> lock{ _mutex };
        ++_frame;
    }

    uint64 VisualLoggerSubsystem::getFrame() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _frame;
    }

    void VisualLoggerSubsystem::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _entryList.clear();
    }

    size_t VisualLoggerSubsystem::getEntryCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _entryList.size();
    }

    void VisualLoggerSubsystem::trimLocked()
    {
        while ( _entryList.size() > kCapacity )
        {
            _entryList.pop_front();
        }
    }

    void VisualLoggerSubsystem::append( VisualLogEntry entry )
    {
        if ( isEnabled() == false )
            return;
        if ( entry._category.empty() )
            entry._category = hashed_string( DebugDrawQueueSubsystem::kDefaultCategoryName ); // 재생이 같은 큐 카테고리로 들어가야 하므로 이름은 큐의 것 하나다
        ScopedLock<mutex> lock{ _mutex };
        entry._frame = _frame;
        _entryList.push_back( std::move( entry ) );
        trimLocked();
    }

    void VisualLoggerSubsystem::logText( uint64 objectID, const hashed_string& category, const AbsolutePosition& position, string_view text, const float4& color )
    {
        if ( isEnabled() )
            append( VisualLogEntry::make( objectID, category, VisualLogShape::Text, position, float3{}, 0.0f, color, text ) );
    }

    void VisualLoggerSubsystem::logLine( uint64 objectID, const hashed_string& category, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, string_view note )
    {
        if ( isEnabled() )
            append( VisualLogEntry::make( objectID, category, VisualLogShape::Line, from, to._value - from._value, 0.0f, color, note ) );
    }

    void VisualLoggerSubsystem::logSphere( uint64 objectID, const hashed_string& category, const AbsolutePosition& center, float32 radius, const float4& color, string_view note )
    {
        if ( isEnabled() )
            append( VisualLogEntry::make( objectID, category, VisualLogShape::Sphere, center, float3{}, radius, color, note ) );
    }

    void VisualLoggerSubsystem::logBox( uint64 objectID, const hashed_string& category, const AbsolutePosition& center, const float3& halfExtent, const float4& color, string_view note )
    {
        if ( isEnabled() )
            append( VisualLogEntry::make( objectID, category, VisualLogShape::Box, center, halfExtent, 0.0f, color, note ) );
    }

    void VisualLoggerSubsystem::logArrow( uint64 objectID, const hashed_string& category, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, string_view note )
    {
        if ( isEnabled() )
            append( VisualLogEntry::make( objectID, category, VisualLogShape::Arrow, from, to._value - from._value, 0.0f, color, note ) );
    }

    void VisualLoggerSubsystem::collect( uint64 firstFrame, uint64 lastFrame, uint64 objectID, const hashed_string& category, vector<VisualLogEntry>& outEntries ) const
    {
        outEntries.clear();
        ScopedLock<mutex> lock{ _mutex };
        // 기록은 프레임 순으로 쌓인다 — HUD 범주가 프레임마다 이번 프레임만 묻는다.
        const auto first = VectorUtil::lowerBoundBy<&VisualLogEntry::_frame>( _entryList, firstFrame );
        for ( auto iterator = first; iterator != _entryList.end() && iterator->_frame <= lastFrame; ++iterator )
        {
            if ( matchesFilter( *iterator, objectID, category ) )
                outEntries.push_back( *iterator );
        }
    }

    bool VisualLoggerSubsystem::findFrameRange( uint64& outFirstFrame, uint64& outLastFrame ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _entryList.empty() )
            return false;
        outFirstFrame = _entryList.front()._frame; // 기록은 프레임 순으로 쌓인다
        outLastFrame  = _entryList.back()._frame;
        return true;
    }

    uint32 VisualLoggerSubsystem::replayFrame( DebugDrawQueueSubsystem& queue, const WorldOrigin& origin, uint64 frame, uint64 objectID, const hashed_string& category ) const
    {
        vector<VisualLogEntry> entries;
        collect( frame, frame, objectID, category, entries );
        for ( const VisualLogEntry& entry : entries )
        {
            switch ( entry._shape )
            {
                case VisualLogShape::Text:
                {
                    queue.drawText( origin, entry._position, entry._text, entry._color, Duration::zero(), entry._category );
                    break;
                }
                case VisualLogShape::Line:
                {
                    queue.drawLine( origin, entry._position, entry._position + entry._extent, entry._color, Duration::zero(), entry._category );
                    break;
                }
                case VisualLogShape::Sphere:
                {
                    queue.drawSphere( origin, entry._position, entry._radius, entry._color, Duration::zero(), entry._category );
                    break;
                }
                case VisualLogShape::Box:
                {
                    queue.drawBox( origin, entry._position, entry._extent, entry._color, Duration::zero(), entry._category );
                    break;
                }
                case VisualLogShape::Arrow:
                {
                    queue.drawArrow( origin, entry._position, entry._position + entry._extent, entry._color, Duration::zero(), entry._category );
                    break;
                }
            }
            // 도형에 붙은 설명은 시작점에 글로 그린다(글 기록은 위에서 이미 그렸다).
            if ( entry._shape != VisualLogShape::Text && entry._text.empty() == false )
                queue.drawText( origin, entry._position, entry._text, entry._color, Duration::zero(), entry._category );
        }
        return static_cast<uint32>( entries.size() );
    }

    bool VisualLoggerSubsystem::saveToFile( const AbsolutePath& absPath ) const
    {
        JSONDocument document;
        JSONValue    root = document.makeObject();
        root.set( "version" ).setUint( kFileFormat._version );
        vector<VisualLogEntry> entries;
        uint64                 frame = 0;
        {
            // 한 번에 뜬다 — 사이에 append · endFrame 이 끼면 기록의 프레임이 `frame` 을 넘어 loadFromFile 이 파일을 거절한다.
            ScopedLock<mutex> lock{ _mutex };
            frame = _frame;
            entries.assign( _entryList.begin(), _entryList.end() );
        }
        root.set( "frame" ).setUint( frame );
        JSONValue nodes = root.set( "entries" );
        nodes.setArray();
        for ( const VisualLogEntry& entry : entries )
        {
            JSONValue node = nodes.pushBack();
            node.setObject();
            node.set( "frame" ).setUint( entry._frame );
            node.set( "object" ).setUint( entry._objectID );
            node.set( "category" ).setString( entry._category.c_str() );
            node.set( "shape" ).setString( getEnumName( entry._shape ) );
            node.set( "text" ).setString( entry._text );
            node.set( "radius" ).setFloat( static_cast<float64>( entry._radius ) );
            const float32 positions[3] = { entry._position._value._x, entry._position._value._y, entry._position._value._z };
            const float32 extents[3]   = { entry._extent._x, entry._extent._y, entry._extent._z };
            const float32 colors[4]    = { entry._color._x, entry._color._y, entry._color._z, entry._color._w };
            writeFloats( node, "position", positions, 3 );
            writeFloats( node, "extent", extents, 3 );
            writeFloats( node, "color", colors, 4 );
        }
        return document.saveToFile( absPath, 1 );
    }

    bool VisualLoggerSubsystem::loadFromFile( const AbsolutePath& diskPath )
    {
        string               text;
        const expected<void> fileRead = FileUtil::readTextFile( diskPath, text );
        if ( fileRead.has_value() == false )
        {
            SW_LOG_ERROR_ID( "VisualLoggerSubsystem.VisualLogCouldNot", "Visual log '%#' could not be read: %#", diskPath.str(), fileRead.error() );
            return false;
        }
        const auto [file, bRead] = JSONFields::readText<VisualLogFile>( text, diskPath.str() );
        if ( file._version != kFileFormat._version )
        {
            SW_LOG_ERROR_ID( "VisualLoggerSubsystem.VisualLogNotVersion", "Visual log '%#' is not a version %# visual log file", diskPath.str(), kFileFormat._version );
            return false;
        }
        if ( bRead == false )
            return false; // 칸 읽기가 기록 번호와 함께 알렸다
        deque<VisualLogEntry> loadedList;
        for ( const VisualLogFileEntry& entry : file._entryList )
        {
            // 질의(`collect` 의 lower_bound · `findFrameRange`)는 기록이 프레임 순이고 다음에 적을 프레임(`frame`)을 넘지 않는다고 본다. 손으로 고친 파일은 그 순서를 지키지 않을 수 있다.
            const bool bOutOfOrder = loadedList.empty() == false && loadedList.back()._frame > entry._frame;
            if ( bOutOfOrder || entry._frame > file._frame )
            {
                SW_LOG_ERROR_ID( "VisualLoggerSubsystem.VisualLogEntryBroken", "Visual log '%#': entry %# is out of frame order", diskPath.str(), static_cast<uint32>( loadedList.size() ) );
                return false;
            }
            loadedList.push_back( entry.makeEntry() );
        }
        ScopedLock<mutex> lock{ _mutex };
        _entryList = std::move( loadedList );
        _frame     = file._frame;
        trimLocked();
        return true;
    }

    // 기록은 개발 도구가 들고, 엔진 쓰기 창구 칸(`IVisualLogger` — 정의는 Engine.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( VisualLoggerSubsystem );
    SW_ENGINE_SUBSYSTEM( VisualLoggerSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        VisualLoggerSubsystem&      logger   = scope.emplaceSubsystem<VisualLoggerSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IVisualLogger>( logger, logger.getEngineVisualLogger() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw

#include "VisualLoggerSubsystem.cpp.gen.inl"
