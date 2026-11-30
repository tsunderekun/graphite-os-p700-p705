#include "mpd.h"
#include <cassert>
#include <vector>

int main() {
    auto p = mpd_parse_playlists({"playlist: Road Trip", "Last-Modified: 2026-01-01", "playlist: Favorites"});
    assert(p.size() == 2 && p[0].name == "Road Trip");
    assert(mpd_count_playlist_tracks({"file: a.ogg", "Title: A", "file: b.ogg"}) == 2);
    auto counts = mpd_split_playlist_counts({
        "file: a.ogg", "file: b.ogg", "list_OK",
        "list_OK",
        "file: c.ogg", "list_OK"});
    assert(counts.size() == 3 && counts[0] == 2 && counts[1] == 0 && counts[2] == 1);
    assert(mpd_valid_playlist_name("Классика"));
    assert(!mpd_valid_playlist_name(""));
    assert(!mpd_valid_playlist_name("../oops"));
    assert(!mpd_valid_playlist_name("a/b"));
    assert(!mpd_valid_playlist_name(std::string(65, 'x')));
}
