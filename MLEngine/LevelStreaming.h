#pragma once
#include "Object.h"
namespace ML
{
	enum class EStreamingState : uint8
	{
		Unloaded,
		Loading,
		Loaded,
		Unloading
	};


    class CLevel;
	
	using FOnLevelLoaded = std::function<void(CLevel*)>;
	
	class MLENGINE_API CLevelStreaming : public CObject
    {
    public:	
        CLevelStreaming();
        virtual ~CLevelStreaming();

		void Update(float DeltaTime);

		void SetOnLoadedCallback(FOnLevelLoaded Callback)
		{
			OnLoaded = Callback;
		}

		void RequestLoad();

		void RequestUnload();
		
		EStreamingState GetState() const
		{
			return State;
		}

		CLevel* GetLevel() const
		{
			return Level;
		}

		std::string GetLevelName() const
		{
			return LevelName;
		}

		std::string GetFilePath() const
		{
			return FilePath; 
		}   
		// Allows std::find on a std::vector<CLevelStreaming*> with a std::string key:
		//     std::find(vec.begin(), vec.end(), std::string("Foo"))
		// dereferences to CLevelStreaming&, so this member == takes effect.
		bool operator==(const std::string& OtherLevelName) const
		{
			return LevelName == OtherLevelName;
		}

		void SetLoadDistance(float Distance )
		{
			mLoadDistance = Distance;
		}
		float GetLoadDistance() const
		{
			return mLoadDistance;
		}
		bool IsLoaded() 
		{
			return EStreamingState::Loaded == State;
		}

		void Initialise(const std::string& InName, const std::string& InPath)
		{
			LevelName = InName;
			FilePath = InPath;
		}

		void SetShouldBeLoaded(bool bIn)
		{
			bShouldBeLoaded = bIn;
		}

		void SetState(EStreamingState InState)
		{
			State = InState;
		}

		void SetLevel(CLevel* InLevel)
		{
			Level = InLevel;
		}

		bool ShouldBeLoaded() const
		{
			return bShouldBeLoaded;
		}

    private:
		EStreamingState State = EStreamingState::Unloaded;
		std::string LevelName;     // 关联的关卡名
		std::string FilePath;      // 关卡文件路径
		CLevel* Level = nullptr;   // 加载完成后指向实际的 Level
		float mLoadDistance = 1000.f;

		FOnLevelLoaded OnLoaded;
		// 加载请求
		bool bShouldBeLoaded = false;
		bool bShouldBeVisible = false;
    };

	
}
