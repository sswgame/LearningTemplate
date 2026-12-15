#include "pch.h"

#include "Engine/Character/Fit/CharacterLODSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/EngineDefaultSettings.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <meshoptimizer.h>

namespace sw
{
    bool CharacterLODSettings::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context( sourceLabel );
        const bool        bLoaded = loadFromRoot( XMLReadUtil::parseRoot( document, xml, sourceLabel, "CharacterLODSettings", root ), root, context );
        (void)context.report();
        return bLoaded;
    }

    bool CharacterLODSettings::loadFromRoot( XMLRootStatus status, const XMLNode& root, ValidationContext& context )
    {
        if ( status != XMLRootStatus::Found )
        {
            context.addError( "CharacterMeshLOD.SettingsMalformed", "malformed XML (expected a <CharacterLODSettings> root)" );
            return false;
        }
        return StagedRead::into( *this, [&]( CharacterLODSettings& staged )
        { return staged.parseRoot( root, context ); } );
    }

    bool CharacterLODSettings::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "CharacterMeshLOD.SettingsCouldNotRead", "Character LOD settings '%#' could not be read", assetID.view() );
            return false;
        }
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context( assetID.view() );
        const bool        bLoaded = loadFromRoot( XMLReadUtil::parseAssetRoot( document, text, assetID, "CharacterLODSettings", root ), root, context );
        (void)context.report();
        return bLoaded;
    }

    // 기동이 한 번 읽는다. 표는 엔진 기본 데이터이고 합친 메시의 캐시 키에 들지 않는다(표를 고치면 다시 시작한다).
    const CharacterLODSettings& CharacterLODSettings::getDefault()
    {
        return EngineDefaultSettings<CharacterLODSettings, &EngineDefaultAssets::_characterLODSettings>::get();
    }

    bool CharacterLODSettings::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        // 판정은 문맥에 적고 읽기를 멈추는 자리에서 낸다.
        const bool bShape = XMLFields::readProperties<CharacterLODSettingsFileShape>( root, context )._bValid;
        if ( XMLFields::hasOnlyFieldChildren<CharacterLODSettingsFileShape>( root, context ) == false || bShape == false )
            return false;
        float32 previousRatio = 1.0f;
        for ( XMLNode level = root.findChild( "Level" ); level.isValid(); level = level.findNextSibling( "Level" ) )
        {
            auto [rule, bRuleRead] = XMLFields::readProperties<CharacterLODLevelRule>( level, context );
            if ( bRuleRead == false )
                return false;
            // 단계가 낮아질수록 비율이 작아져야 한다. 칸 · 범위는 PROPERTY 가 보고 여기서는 앞 단계와의 관계만 본다.
            const bool bValid = 0.0f < rule._triangleRatio && rule._triangleRatio < previousRatio;
            if ( bValid == false )
            {
                context.addError( "CharacterMeshLOD.SettingsLevelInvalid", "level %# needs triangle_ratio in (0, previous level)", static_cast<uint32>( _listLevel.size() ) + 1u );
                return false;
            }
            _listLevel.push_back( rule );
            previousRatio = rule._triangleRatio;
        }
        return true;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct CharacterMeshLODInternal
        {
            /** @brief 단계 하나에서 인덱스 범위 하나(구간 또는 메시 전체)의 단순화 입력과 결과입니다. */
            struct RangeResult
            {
                CharacterLODLevelRule _rule{};                     ///< 이 범위에 쓴 규칙(구간 규칙을 곱한 표 값)
                uint32                _firstIndex{ 0 };            ///< LOD 0 인덱스 흐름 안 시작
                uint32                _indexCount{ 0 };            ///< LOD 0 인덱스 수
                vector<uint32>        _listIndex{};                ///< 남은 인덱스(번호는 LOD 0 정점)
                float32               _error{ 0.0f };              ///< 단순화 오차(메시 크기에 대한 비율)
                uint8                 _bDropped{ SW_FALSE };       ///< 구간 규칙이 이 단계부터 뺐다(빈 범위)
                uint8                 _bReachedTarget{ SW_FALSE }; ///< 목표 삼각형 수까지 줄였다. 거짓이면 허용 오차에 막혀 멈췄다
            };

            /** @brief @p inoutRange 를 그 규칙으로, 허용 오차만 @p maxError 로 단순화해 결과 칸을 채웁니다. */
            static void simplifyRange( const Mesh& mesh, float32 maxError, RangeResult& inoutRange )
            {
                inoutRange._listIndex.clear();
                inoutRange._error          = 0.0f;
                inoutRange._bReachedTarget = SW_TRUE;
                const uint32 indexCount    = inoutRange._indexCount;
                if ( inoutRange._bDropped == SW_TRUE || indexCount == 0 )
                    return;
                const CharacterLODLevelRule& rule                = inoutRange._rule;
                const vector<MeshVertex>&    listVertex          = mesh.getCPUView().getVertices();
                const uint32*                pSource             = mesh.getIndices().data() + inoutRange._firstIndex;
                const uint32                 sourceTriangleCount = indexCount / 3u;
                const size_t                 targetCount         = MathUtil::max( static_cast<size_t>( static_cast<float32>( sourceTriangleCount ) * rule._triangleRatio ), size_t( 1 ) ) * 3u;
                inoutRange._listIndex.resize( indexCount );
                // 언리얼 스켈레탈 메시 감소처럼 가까운 단계는 경계 · 이음매를 지키고 먼 단계는 풀어 준다(표가 단계마다 정한다). 법선을 오차에 넣어 이음매를 넘어도 음영이 덜 망가진다.
                const unsigned int simplifyFlags = ( rule._bLockBorder ? meshopt_SimplifyLockBorder : 0u ) | ( rule._bPermissive ? meshopt_SimplifyPermissive : 0u ) |
                                                   ( rule._bPrune ? meshopt_SimplifyPrune : 0u );
                constexpr float32 arrNormalWeight[3] = { 0.5f, 0.5f, 0.5f };
                const size_t      kept               = meshopt_simplifyWithAttributes( inoutRange._listIndex.data(), pSource, indexCount, &listVertex[0]._arrPosition[0], listVertex.size(), sizeof( MeshVertex ),
                                                                                       &listVertex[0]._arrNormal[0], sizeof( MeshVertex ), arrNormalWeight, 3, nullptr, targetCount, maxError, simplifyFlags, &inoutRange._error );
                inoutRange._bReachedTarget           = kept <= targetCount ? SW_TRUE : SW_FALSE;
                // 단순화는 삼각형 순서를 정점 캐시에 맞추지 않는다. 다시 맞춘다(meshoptimizer 권장 순서, 임포터 `ModelImportGeometry` 와 같다).
                meshopt_optimizeVertexCache( inoutRange._listIndex.data(), inoutRange._listIndex.data(), kept, listVertex.size() );
                inoutRange._listIndex.resize( kept );
            }

            /**
             * @brief 단계 하나의 범위들을 같은 오차로 맞춥니다. 목표 삼각형 수에 닿은 범위들의 가장 큰 오차를 단계 오차로 잡고, 목표에 못 닿은 채 그보다 큰 오차까지 간 범위는 그 오차로 다시 줄입니다.
             * @details 단계 오차는 구간 중 가장 큰 것이고 런타임이 그 값으로 단계를 고른다. 목표에 못 닿는 구간 하나(경계를 잠근 옷 조각)가 허용 오차 끝까지 가면
             *          삼각형은 거의 그대로인데 단계 전체가 훨씬 가까이에서만 그려진다(locomotion2d 400 명이 모두 LOD 1 로 남아 스킨 변형 풀이 넘쳤다).
             *          Nanite · Godot 의 오차 기반 LOD 처럼 한 단계 안의 오차를 고르게 두고, 줄이기 어려운 구간이 삼각형을 더 남긴다.
             */
            static void clampRangeErrors( const Mesh& mesh, vector<RangeResult>& inoutListRange )
            {
                bool    bAnyReached  = false;
                float32 reachedError = 0.0f;
                for ( const RangeResult& range : inoutListRange )
                {
                    const bool bKept = range._bDropped != SW_TRUE && range._indexCount != 0;
                    if ( bKept == false || range._bReachedTarget == SW_FALSE )
                        continue;
                    bAnyReached  = true;
                    reachedError = MathUtil::max( reachedError, range._error );
                }
                if ( bAnyReached == false )
                    return; // 어느 범위도 목표에 닿지 않았다. 허용 오차가 단계 오차다
                for ( RangeResult& range : inoutListRange )
                {
                    if ( range._bReachedTarget == SW_FALSE && range._error > reachedError )
                        simplifyRange( mesh, reachedError, range );
                }
            }
        };
    } // namespace

    bool CharacterLODSettings::buildLODs( Mesh& inoutMesh, const CharacterLODSettings& settings, const vector<CharacterLODSectionRule>& listRule )
    {
        using Internal = CharacterMeshLODInternal;
        if ( settings._listLevel.empty() || inoutMesh.getIndexCount() == 0 )
            return true;
        const vector<MeshSection>&    listSection = inoutMesh.getSections();
        const vector<MeshVertex>&     listVertex  = inoutMesh.getCPUView().getVertices();
        const vector<MeshSkinVertex>& listSkin    = inoutMesh.getSkinVertices();
        vector<MeshLODLevel>          listLevel;
        vector<uint32>                listLevelIndex;
        vector<uint32>                listNewIndex;
        // 구간마다 따로 줄인다. 머티리얼 경계가 섞이지 않고 구간 범위가 그대로 이어 붙는다. 구간이 없으면 메시 전체가 범위 하나다.
        vector<Internal::RangeResult> listRange( listSection.empty() ? 1u : listSection.size() );
        // 단계 오차를 메시 공간 거리로 싣는다(meshoptimizer.h `meshopt_simplifyScale` — 상대 오차 × 이 배율). 런타임이 화면 오차로 고른다(`MeshLODSubsystem`).
        const float32 errorScale    = meshopt_simplifyScale( &listVertex[0]._arrPosition[0], listVertex.size(), sizeof( MeshVertex ) );
        float32       previousError = 0.0f;
        for ( size_t levelIndex = 0; levelIndex < settings._listLevel.size(); ++levelIndex )
        {
            const CharacterLODLevelRule& rule = settings._listLevel[levelIndex];
            MeshLODLevel                 level{};
            for ( size_t rangeIndex = 0; rangeIndex < listRange.size(); ++rangeIndex )
            {
                Internal::RangeResult& range = listRange[rangeIndex];
                range._rule                  = rule;
                range._firstIndex            = 0;
                range._indexCount            = inoutMesh.getIndexCount();
                range._bDropped              = SW_FALSE;
                if ( listSection.empty() == false )
                {
                    const MeshSection&             section      = listSection[rangeIndex];
                    const CharacterLODSectionRule* pSectionRule = VectorUtil::findBy<&CharacterLODSectionRule::_section>( listRule, section._name );
                    range._firstIndex                           = section._firstIndex;
                    range._indexCount                           = section._indexCount;
                    range._bDropped                             = ( pSectionRule != nullptr && pSectionRule->_dropLevel > 0 && levelIndex + 1u >= pSectionRule->_dropLevel ) ? SW_TRUE : SW_FALSE;
                    if ( pSectionRule != nullptr )
                    {
                        range._rule._triangleRatio = MathUtil::min( rule._triangleRatio * pSectionRule->_detail, 1.0f );
                        range._rule._maxError      = rule._maxError / pSectionRule->_detail;
                    }
                }
                Internal::simplifyRange( inoutMesh, range._rule._maxError, range );
            }
            Internal::clampRangeErrors( inoutMesh, listRange );
            float32 relativeError = 0.0f;
            listLevelIndex.clear();
            for ( const Internal::RangeResult& range : listRange )
            {
                // 뺀 구간은 빈 범위다. 이 단계부터 그 구간을 그리지 않는다.
                if ( listSection.empty() == false )
                    level._listSectionRange.push_back( MeshLODSectionRange{ static_cast<uint32>( listLevelIndex.size() ), static_cast<uint32>( range._listIndex.size() ) } );
                listLevelIndex.insert( listLevelIndex.end(), range._listIndex.begin(), range._listIndex.end() );
                relativeError = MathUtil::max( relativeError, range._error );
            }
            // 단계마다 LOD 0 에서 따로 줄여 거친 단계의 오차가 작게 나올 수 있다. 앞 단계와의 최대로 단계 순서와 맞춘다(`Mesh::setLODs`).
            level._error  = MathUtil::max( relativeError * errorScale, previousError );
            previousError = level._error;
            if ( listLevelIndex.empty() || listLevelIndex.size() >= inoutMesh.getIndexCount() )
            {
                SW_LOG_ERROR_ID( "CharacterMeshLOD.LevelNotReduced", "Character LOD %# kept %# of %# indices - adjust triangle_ratio / max_error (engine/characters/characterlod.xml), the mesh keeps LOD 0 only",
                                 static_cast<uint32>( levelIndex ) + 1u, static_cast<uint32>( listLevelIndex.size() ), inoutMesh.getIndexCount() );
                return false;
            }
            // 이 단계가 쓰는 정점만 처음 쓰인 순서로 모은다 — 고른 단계 하나만 스키닝하므로 정점이 적을수록 싸다.
            listNewIndex.assign( listVertex.size(), constant::invalid_index::kUint32 );
            for ( uint32& index : listLevelIndex )
            {
                if ( listNewIndex[index] == constant::invalid_index::kUint32 )
                {
                    listNewIndex[index] = static_cast<uint32>( level._listVertex.size() );
                    level._listVertex.push_back( listVertex[index] );
                    if ( listSkin.empty() == false )
                        level._listSkinVertex.push_back( listSkin[index] );
                }
                index = listNewIndex[index];
            }
            level._listIndex = listLevelIndex;
            listLevel.push_back( std::move( level ) );
        }
        utf8 arrSummary[constant::buffer::kMax256]{};
        for ( const MeshLODLevel& level : listLevel )
        {
            formatTruncated( arrSummary + std::strlen( arrSummary ), constant::buffer::kMax256 - std::strlen( arrSummary ), " %#/%# (error %#)", static_cast<uint32>( level._listIndex.size() / 3u ),
                             static_cast<uint32>( level._listVertex.size() ), level._error );
        }
        if ( inoutMesh.setLODs( std::move( listLevel ) ) == false )
            return false; // setLODs 가 까닭을 남겼다
        // 단계마다 남은 삼각형 / 정점과 단계 오차(메시 공간) — 표(characterlod.xml)를 맞출 때 본다. 차림마다 한 번이다.
        SW_LOG_INFO_ID( "CharacterMeshLOD.LevelsBuilt", "Character LODs built from %# triangles / %# vertices:%#", inoutMesh.getIndexCount() / 3u, inoutMesh.getVertexCount(), arrSummary );
        return true;
    }

    /** @brief 캐릭터 LOD 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( CharacterLOD, AssetTypeDef::makeDataFile( "characterlod", AssetPathRule{ {}, {}, "/characters/characterlod.xml" }, AssetTypeLoader::of<CharacterLODSettings>() ) );
} // namespace sw
