#pragma once

// テープへ録画している間、Write_Dvhs.dll が保持する名前付きミューテックス(所有はせず、有無だけを見る)
constexpr wchar_t DECK_RECORDING_MUTEX_NAME[] = L"Local\\TvtTape_DeckRecording";
