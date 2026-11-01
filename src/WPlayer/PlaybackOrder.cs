namespace WPlayer;

public sealed class PlaybackOrder
{
    private readonly Random random;
    private readonly List<Guid> history = [];
    private readonly List<Guid> shuffleBag = [];
    private int historyIndex = -1;
    private PlaybackMode mode;
    private bool shuffleStarted;

    public PlaybackOrder(Random? random = null)
    {
        this.random = random ?? Random.Shared;
    }

    public void Reset()
    {
        history.Clear();
        shuffleBag.Clear();
        historyIndex = -1;
        shuffleStarted = false;
    }

    public void Select(Guid id)
    {
        if (historyIndex >= 0 && history[historyIndex] == id) {
            return;
        }
        if (historyIndex + 1 < history.Count) {
            history.RemoveRange(historyIndex + 1, history.Count - historyIndex - 1);
        }
        history.Add(id);
        historyIndex = history.Count - 1;
        shuffleBag.Remove(id);
    }

    public Guid? Next(IReadOnlyList<Guid> tracks, Guid? current, PlaybackMode playbackMode, bool ended = false)
    {
        if (tracks.Count == 0) {
            return null;
        }
        if (mode != playbackMode) {
            shuffleBag.Clear();
            shuffleStarted = false;
            mode = playbackMode;
        }
        if (ended && playbackMode == PlaybackMode.SingleFile) return null;
        if (ended && playbackMode == PlaybackMode.RepeatOne && current.HasValue && tracks.Contains(current.Value)) {
            return current;
        }
        if (historyIndex + 1 < history.Count && playbackMode is PlaybackMode.Shuffle or PlaybackMode.Random) {
            while (++historyIndex < history.Count) {
                if (tracks.Contains(history[historyIndex])) {
                    return history[historyIndex];
                }
            }
            historyIndex = history.Count - 1;
        }
        Guid next;
        int index = current.HasValue ? tracks.ToList().IndexOf(current.Value) : -1;
        if (playbackMode == PlaybackMode.Shuffle) {
            shuffleBag.RemoveAll(id => !tracks.Contains(id) || id == current);
            if (shuffleBag.Count == 0) {
                shuffleBag.AddRange(tracks.Where(id => shuffleStarted || id != current).OrderBy(_ => random.Next()));
                shuffleStarted = true;
                if (shuffleBag.Count == 0) {
                    shuffleBag.Add(tracks[0]);
                }
                if (shuffleBag.Count > 1 && shuffleBag[0] == current) {
                    int swap = random.Next(1, shuffleBag.Count);
                    (shuffleBag[0], shuffleBag[swap]) = (shuffleBag[swap], shuffleBag[0]);
                }
            }
            next = shuffleBag[0];
            shuffleBag.RemoveAt(0);
        }
        else if (playbackMode == PlaybackMode.Random) {
            var candidates = tracks.Where(id => id != current).ToList();
            next = candidates.Count == 0 ? tracks[0] : candidates[random.Next(candidates.Count)];
        }
        else {
            if (index + 1 >= tracks.Count) {
                if (ended && playbackMode is PlaybackMode.InOrder or PlaybackMode.RepeatOne) {
                    return null;
                }
                index = -1;
            }
            next = tracks[index + 1];
        }
        Select(next);
        return next;
    }

    public Guid? Previous(IReadOnlyList<Guid> tracks, Guid? current, PlaybackMode playbackMode)
    {
        if (tracks.Count == 0) {
            return null;
        }
        if (playbackMode is PlaybackMode.Shuffle or PlaybackMode.Random) {
            while (historyIndex > 0) {
                Guid previous = history[--historyIndex];
                if (tracks.Contains(previous)) {
                    return previous;
                }
            }
            return current ?? tracks[0];
        }
        int index = current.HasValue ? tracks.ToList().IndexOf(current.Value) : 0;
        Guid result = tracks[(index - 1 + tracks.Count) % tracks.Count];
        Select(result);
        return result;
    }
}
