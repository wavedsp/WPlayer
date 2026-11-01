using System.Collections.ObjectModel;

namespace WPlayer;

internal static class Reordering
{
    internal static List<T> Move<T>(IReadOnlyList<T> items, IReadOnlyCollection<T> moving, int insertion)
        where T : class
    {
        if (insertion < 0 || insertion > items.Count || moving.Count == 0 ||
            moving.Any(item => !items.Contains(item))) {
            throw new InvalidOperationException("The dragged items are no longer in this list.");
        }
        var selected = moving.ToHashSet();
        var block = items.Where(selected.Contains).ToList();
        int destination = items.Take(insertion).Count(item => !selected.Contains(item));
        var result = items.Where(item => !selected.Contains(item)).ToList();
        result.InsertRange(destination, block);
        return result;
    }

    internal static void Apply<T>(ObservableCollection<T> collection, IReadOnlyList<T> ordered)
    {
        for (int i = 0; i < ordered.Count; i++) {
            int current = collection.IndexOf(ordered[i]);
            if (current != i) collection.Move(current, i);
        }
    }
}
