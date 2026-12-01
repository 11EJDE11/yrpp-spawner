/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
*
*  This program is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation, either version 3 of the License, or
*  (at your option) any later version.
*
*  This program is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with this program.If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once



namespace ReplaySystem
{
	namespace Seek
	{
		// Successful existing saves are eligible only outside simulation updates.
		void SetRecordingSimulationInProgress(bool inProgress);
		// Clears this recording's staged saves, and those of games that died without closing theirs.
		void OnRecordingStarted();
		void OnGameSaved(const wchar_t* path);
		// Embeds the staged saves best placed for the recording's length, then deletes them all.
		void FinishRecordingCheckpoints();

		// Frames between playback-generated keyframes. Zero still allows embedded checkpoints.
		int KeyframeInterval();

		// Opens the keyframe store for a replay and drops the frame-zero keyframe. Called once, as
		// playback starts.
		void OnPlaybackStarted();

		// Deletes every keyframe written for this playback.
		void OnPlaybackStopped();

		void ServiceFrameStart();

		bool RequestSeek(int targetFrame, bool pauseOnArrival = false);

		// True from RequestSeek until the target frame arrives. Playback is running flat out and
		// mostly not drawing while this holds.
		bool IsSeeking();

		// The sidebar's cameos, factory links and super weapons for the current player, as a keyframe
		// load leaves them.
		void RebuildSidebar();

		// Stops a seek on whatever frame it has reached and returns to normal-speed, unpaused
		// playback. A keyframe load still waiting for the next frame is dropped. Returns false when
		// no seek was running.
		bool CancelSeek();

		// Whether this frame's GScreenClass::Render should be skipped. A seek still draws one frame
		// in every SeekRenderInterval, so a long one does not look like a hang.
		bool ShouldSkipRenderThisFrame();

		// Called once per rendered frame while seeking, to pace the occasional drawn frame.
		void CountRenderedFrame();

		// The earliest frame a backwards seek can reach, which is the oldest keyframe still held.
		int EarliestSeekableFrame();

		// Frames that hold a keyframe, oldest first, for the seek bar to tick. Count is capped by
		// the caller's array size; returns how many were written.
		int CollectKeyframeFrames(int* outFrames, int maxFrames);

		// The frame playback has reached, which is the engine's own frame counter.
		int CurrentFrame();

		// How long the replay is, in frames: the recording's own count when it shut down cleanly,
		// otherwise the furthest frame playback has seen. Never less than CurrentFrame.
		int TotalFrames();

		// Frames per second the recording ran at, for turning frame numbers into clock times.
		int RecordedFPS();

		// True while a keyframe load is running, so the scenario-start hooks leave the in-flight
		// playback alone instead of reopening the replay from the beginning.
		bool IsLoadInProgress();

	}
}
