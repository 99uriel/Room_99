#include "Comp.h"

namespace room99::comp
{

namespace
{
    constexpr double tiny = 1.0e-3;   // shorter than this is not a piece, a gap or an overlap

    struct Range
    {
        double a = 0, b = 0;
        double length() const               { return b - a; }
        Range with (Range o) const          { return { std::max (a, o.a), std::min (b, o.b) }; }
        bool meets (Range o) const          { return with (o).length() > tiny; }
        bool holds (Range o) const          { return a < o.a + tiny && b > o.b - tiny; }
    };

    /** A copy: the edits below add and take out clips while they go through the list. */
    juce::Array<te::Clip*> clipsOf (te::ClipTrack& track)     { return track.getClips(); }

    Range rangeOf (te::Clip& c)
    {
        auto r = c.getEditTimeRange();
        return { r.getStart().inSeconds(), r.getEnd().inSeconds() };
    }

    double originOf (te::Clip& c)           { return rangeOf (c).a - c.getPosition().getOffset().inSeconds(); }   // where its WAV begins
    bool sameSource (te::Clip& a, te::Clip& b)  { return a.getCurrentSourceFile() == b.getCurrentSourceFile(); }
    bool sameTake (te::Clip& a, te::Clip& b)    { return sameSource (a, b) && std::abs (originOf (a) - originOf (b)) < 1.0e-4; }

    bool isPiece (te::ClipTrack& track, te::Clip& c)
    {
        for (auto o : clipsOf (track))
            if (o != &c && sameSource (*o, c))
                return true;

        return false;
    }

    /** Both can't sound at once. */
    bool collide (te::ClipTrack& track, te::Clip& a, te::Clip& b)
    {
        return isPiece (track, a) || isPiece (track, b) ? rangeOf (a).meets (rangeOf (b)) : takesOverlap (a, b);
    }

    std::vector<Range> without (std::vector<Range> from, Range hole)
    {
        std::vector<Range> left;

        for (auto r : from)
        {
            if (! r.meets (hole))                 { left.push_back (r); continue; }
            if (hole.a - r.a > tiny)              left.push_back ({ r.a, hole.a });
            if (r.b - hole.b > tiny)              left.push_back ({ hole.b, r.b });
        }

        return left;
    }

    /** The parts of a stretch where no take sounds (`except` doesn't count). */
    std::vector<Range> silentIn (te::ClipTrack& track, Range r, te::Clip* except = nullptr)
    {
        std::vector<Range> left { r };

        for (auto c : clipsOf (track))
            if (c != except && ! c->isMuted())
                left = without (left, rangeOf (*c));

        return left;
    }

    /** Cuts a clip in two and returns the new one: the right half, or the left one with keepRight. */
    te::Clip* cut (te::ClipTrack& track, te::Clip& clip, double at, bool keepRight = false)
    {
        auto piece = track.splitClip (clip, te::TimePosition::fromSeconds (at));

        if (piece == nullptr)
            return nullptr;

        auto um = &track.edit.getUndoManager();
        auto trimmed = clip.state.getProperty (trimmedProperty);
        piece->state.setProperty (trimmedProperty, piece->getPosition().getOffset().inSeconds(), um);

        if (keepRight)
        {
            auto left = clip.getPosition(), right = piece->getPosition();
            clip.setPosition (right);
            clip.state.setProperty (trimmedProperty, right.getOffset().inSeconds(), um);
            piece->setPosition (left);
            if (trimmed.isVoid()) piece->state.removeProperty (trimmedProperty, um);
            else                  piece->state.setProperty (trimmedProperty, trimmed, um);
        }

        return piece;
    }

    /** Silences a clip, or lets it sound, only inside `r`. What is left of it stays in the same clip when it can. */
    void setPart (te::ClipTrack& track, te::Clip& clip, Range r, bool muted)
    {
        auto own = rangeOf (clip);

        if (clip.isMuted() == muted || ! own.meets (r))
            return;

        auto part = &clip;

        if (r.a - own.a > tiny)
            part = cut (track, clip, r.a);

        if (part != nullptr && own.b - r.b > tiny)
        {
            auto piece = cut (track, *part, r.b, part == &clip);
            if (part == &clip) part = piece;
        }

        if (part != nullptr)
            part->setMuted (muted);
    }

    /** Inside `r` only this clip sounds. */
    void win (te::ClipTrack& track, te::Clip& winner, Range r)
    {
        r = r.with (rangeOf (winner));

        for (auto c : clipsOf (track))
            if (c != &winner)
                setPart (track, *c, r, true);

        setPart (track, winner, r, false);
    }

    /** Joins the pieces of a take that go on with each other inside `r` and sound alike. */
    void joinPieces (te::ClipTrack& track, Range r)
    {
        auto joinOne = [&]
        {
            for (auto c : clipsOf (track))
                for (auto d : clipsOf (track))
                {
                    auto x = dynamic_cast<te::AudioClipBase*> (c), y = dynamic_cast<te::AudioClipBase*> (d);

                    if (x == nullptr || y == nullptr || x == y || x->isMuted() != y->isMuted() || ! sameTake (*x, *y))
                        continue;

                    const auto rx = rangeOf (*x), ry = rangeOf (*y);

                    if (std::abs (rx.b - ry.a) > 1.0e-4 || rx.b < r.a - tiny || rx.b > r.b + tiny
                         || std::abs (x->getGainDB() - y->getGainDB()) > 0.01f
                         || x->getFadeOut().inSeconds() > 0.006 || y->getFadeIn().inSeconds() > 0.006)   // a fade made by hand stays
                        continue;

                    // the older clip stays, with the start of one and the end of the other
                    auto um = &track.edit.getUndoManager();
                    auto keep = x->itemID.getRawID() < y->itemID.getRawID() ? x : y;
                    auto fadeIn = x->getFadeIn(), fadeOut = y->getFadeOut();
                    auto trimmed = x->state.getProperty (trimmedProperty);
                    te::ClipPosition whole { { x->getPosition().getStart(), y->getPosition().getEnd() }, x->getPosition().getOffset() };

                    (keep == x ? y : x)->removeFromParent();
                    keep->setPosition (whole);
                    keep->setFadeIn (fadeIn);
                    keep->setFadeOut (fadeOut);
                    if (trimmed.isVoid()) keep->state.removeProperty (trimmedProperty, um);
                    else                  keep->state.setProperty (trimmedProperty, trimmed, um);
                    return true;
                }

            return false;
        };

        while (joinOne()) {}
    }

    /** What a clip that sounds covers goes silent: only that part if there are pieces, the whole take if there aren't. */
    void silenceCovered (te::ClipTrack& track, te::Clip& clip)
    {
        if (clip.isMuted())
            return;

        const auto r = rangeOf (clip);
        bool cutSome = false;

        for (auto other : clipsOf (track))
        {
            if (other == &clip || other->isMuted() || ! collide (track, *other, clip))
                continue;

            if (isPiece (track, *other) || isPiece (track, clip))
            {
                setPart (track, *other, r, true);
                cutSome = true;
            }
            else
            {
                other->setMuted (true);
            }
        }

        if (cutSome)
            joinPieces (track, r);
    }

    /** Whole takes under `was` play again if nothing else sounds there. The newest goes first. */
    void playUncovered (te::ClipTrack& track, Range was)
    {
        std::vector<te::Clip*> silenced;

        for (auto c : clipsOf (track))
            if (auto r = rangeOf (*c); c->isMuted() && r.with (was).length() > std::min ({ 2.0, r.length() / 2, was.length() / 2 }))
                silenced.push_back (c);

        std::sort (silenced.begin(), silenced.end(), [] (auto a, auto b) { return a->itemID.getRawID() > b->itemID.getRawID(); });

        for (auto take : silenced)
        {
            auto clips = clipsOf (track);

            if (std::none_of (clips.begin(), clips.end(),
                              [&] (auto c) { return c != take && ! c->isMuted() && collide (track, *c, *take); }))
                take->setMuted (false);
        }
    }

    /** The silenced piece that goes on with the take sounding right before (or after) a gap. */
    te::Clip* continuation (te::ClipTrack& track, Range gap, bool before, te::Clip* except = nullptr)
    {
        const double edge = before ? gap.a : gap.b;

        for (auto n : clipsOf (track))
        {
            const auto rn = rangeOf (*n);

            if (n == except || n->isMuted() || std::abs ((before ? rn.b : rn.a) - edge) > tiny)
                continue;

            for (auto m : clipsOf (track))
                if (auto r = rangeOf (*m); m->isMuted() && sameTake (*m, *n) && r.meets (gap)
                                            && (before ? r.a < edge + tiny : r.b > edge - tiny))
                    return m;
        }

        return nullptr;
    }

    /** Pieces have later ids than their take: the age of a take is that of its first clip. */
    juce::uint64 ageOf (te::ClipTrack& track, te::Clip& clip)
    {
        auto id = clip.itemID.getRawID();

        for (auto c : clipsOf (track))
            if (sameSource (*c, clip))
                id = std::min (id, c->itemID.getRawID());

        return id;
    }

    /** Fills what went silent inside `was`: first the take next to the gap goes on; if there is none and the gap
        lasts at least `shortest`, the newest take that has something there. */
    void fillGaps (te::ClipTrack& track, Range was, double shortest, te::Clip* moved = nullptr)
    {
        auto fillOne = [&]
        {
            for (auto gap : silentIn (track, was))
            {
                te::Clip* take = nullptr;
                auto r = gap;

                for (auto except : { moved, (te::Clip*) nullptr })   // the one that moved, only if no other can
                    for (bool before : { true, false })
                        if (take == nullptr)
                            take = continuation (track, gap, before, except);

                if (take == nullptr && gap.length() >= shortest - tiny)
                {
                    for (auto c : clipsOf (track))
                        if (c->isMuted() && rangeOf (*c).with (gap).length() > gap.length() / 2
                             && (take == nullptr || ageOf (track, *c) > ageOf (track, *take)))
                            take = c;

                    if (take != nullptr)   // not only the gap: all it has around it without another take sounding
                        for (auto free : silentIn (track, rangeOf (*take)))
                            if (free.meets (gap))
                                r = { std::min (r.a, free.a), std::max (r.b, free.b) };
                }

                if (take != nullptr)
                {
                    win (track, *take, r);
                    joinPieces (track, r);
                    return true;
                }
            }

            return false;
        };

        for (int i = 0; i < 100 && fillOne(); ++i) {}
    }

    /** The clip goes on from another one that sounds too: it was cut there by hand (S), not to choose a take. */
    bool cutByHand (te::ClipTrack& track, te::Clip& clip)
    {
        const auto r = rangeOf (clip);

        for (auto o : clipsOf (track))
            if (o != &clip && ! o->isMuted() && sameTake (*o, clip)
                 && (std::abs (rangeOf (*o).b - r.a) < tiny || std::abs (rangeOf (*o).a - r.b) < tiny))
                return true;

        return false;
    }

    bool piecesIn (te::ClipTrack& track, Range r)
    {
        for (auto c : clipsOf (track))
            if (rangeOf (*c).meets (r) && isPiece (track, *c))
                return true;

        return false;
    }

    constexpr double never = 1.0e9;
}

//==============================================================================
bool takesOverlap (te::Clip& a, te::Clip& b)
{
    const auto ra = rangeOf (a), rb = rangeOf (b);
    return ra.with (rb).length() > std::min ({ 2.0, ra.length() / 2, rb.length() / 2 });
}

/** Two pieces of the same recording that still touch keep playing as one, without fades between them. */
void softenCuts (te::ClipTrack& track)
{
    const auto fade = te::TimeDuration::fromSeconds (0.005);
    const auto touches = [] (te::Clip& before, te::Clip& after)
    {
        return before.isMuted() == after.isMuted() && sameTake (before, after)
            && std::abs (rangeOf (after).a - rangeOf (before).b) < 1.0e-4;
    };

    for (auto c : clipsOf (track))
    {
        auto clip = dynamic_cast<te::AudioClipBase*> (c);

        if (clip == nullptr)
            continue;

        bool openStart = true, openEnd = true;

        for (auto other : clipsOf (track))
        {
            openStart = openStart && (other == c || ! touches (*other, *c));
            openEnd   = openEnd   && (other == c || ! touches (*c, *other));
        }

        if (openStart ? clip->getFadeIn() < fade : clip->getFadeIn() == fade)    clip->setFadeIn  (openStart ? fade : te::TimeDuration());
        if (openEnd   ? clip->getFadeOut() < fade : clip->getFadeOut() == fade)  clip->setFadeOut (openEnd   ? fade : te::TimeDuration());
    }
}

bool choose (te::ClipTrack& track, te::Clip& take, double start, double end)
{
    Range wanted { std::max (0.0, start), end };

    // almost on an edge is on the edge: no crumbs of a few milliseconds
    const double near = std::min (0.05, wanted.length() / 4);
    auto snap = [&] (double t)
    {
        double best = t, distance = near;

        for (auto c : clipsOf (track))
            if (! c->isMuted() || sameSource (*c, take))
                for (auto edge : { rangeOf (*c).a, rangeOf (*c).b })
                    if (std::abs (edge - t) < distance)
                    {
                        distance = std::abs (edge - t);
                        best = edge;
                    }

        return best;
    };

    wanted = { snap (wanted.a), snap (wanted.b) };

    if (wanted.length() < 0.05)
        return false;

    // Each piece of the take gives what it has there. One that was moved on top of another only gives what the other lacks.
    std::vector<te::Clip*> pieces;

    for (auto c : clipsOf (track))
        if (sameSource (*c, take))
            pieces.push_back (c);

    auto rank = [&] (te::Clip* c) { return c == &take ? 0 : sameTake (*c, take) ? 1 : 2; };
    std::stable_sort (pieces.begin(), pieces.end(), [&] (auto a, auto b) { return rank (a) < rank (b); });

    std::vector<Range> left { wanted };
    std::vector<std::pair<double, Range>> parts;   // where the WAV begins, and the stretch

    for (auto c : pieces)
    {
        const auto own = rangeOf (*c);

        for (auto r : left)
            if (r.meets (own))
                parts.push_back ({ originOf (*c), r.with (own) });

        left = without (left, own);
    }

    for (auto& [origin, r] : parts)
        for (auto c : clipsOf (track))
            if (sameSource (*c, take) && std::abs (originOf (*c) - origin) < 1.0e-4 && rangeOf (*c).holds (r))
            {
                win (track, *c, r);
                break;
            }

    joinPieces (track, wanted);
    softenCuts (track);
    return ! parts.empty();
}

void play (te::ClipTrack& track, te::Clip& clip)
{
    const auto r = rangeOf (clip);
    clip.setMuted (false);
    silenceCovered (track, clip);

    if (piecesIn (track, r))
        softenCuts (track);
}

void remove (te::ClipTrack& track, te::Clip& clip)
{
    const auto was = rangeOf (clip);
    const bool sounded = ! clip.isMuted(), byHand = cutByHand (track, clip);

    clip.removeFromParent();

    if (sounded)
    {
        fillGaps (track, was, byHand ? never : std::min (1.0, was.length() / 2));
        playUncovered (track, was);
    }

    softenCuts (track);
}

void move (te::ClipTrack& track, te::Clip& clip, te::ClipPosition position)
{
    const auto was = rangeOf (clip);
    const bool sounded = ! clip.isMuted(), others = piecesIn (track, was) && ! cutByHand (track, clip);

    clip.setPosition (position);

    if (sounded)
    {
        silenceCovered (track, clip);
        fillGaps (track, was, others ? std::min (2.0, was.length() / 2) : never, &clip);
        playUncovered (track, was);
    }

    softenCuts (track);
}

bool moveTo (te::ClipTrack& from, te::Clip& clip, te::ClipTrack& to, te::ClipPosition position)
{
    if (! clip.moveTo (to))
        return false;

    softenCuts (from);
    clip.setPosition (position);
    play (to, clip);
    softenCuts (to);
    return true;
}

void trim (te::ClipTrack& track, te::Clip& clip, double start, double end)
{
    const auto was = rangeOf (clip);
    const double origin = originOf (clip);
    const bool sounded = ! clip.isMuted();

    // Between two chosen takes the edge is where one hands over to the other: the neighbour goes on, and nothing is cut off.
    if (sounded)
        for (bool left : { true, false })
        {
            const Range gap = left ? Range { was.a, std::min (start, was.b) } : Range { std::max (end, was.a), was.b };

            if (gap.length() > tiny)
                if (auto next = continuation (track, gap, left, &clip); next != nullptr && ! sameTake (*next, clip))
                    win (track, *next, gap);
        }

    if (auto now = rangeOf (clip); std::abs (now.a - start) > 1.0e-6 || std::abs (now.b - end) > 1.0e-6)
    {
        clip.setPosition ({ { te::TimePosition::fromSeconds (start), te::TimePosition::fromSeconds (end) },
                            te::TimeDuration::fromSeconds (start - origin) });

        if (std::abs (now.a - start) > 1.0e-4)
            clip.state.setProperty (trimmedProperty, start - origin, &track.edit.getUndoManager());
    }

    // an edge pulled over other pieces of the same take takes their audio in, so it isn't there twice
    const Range now { start, end };

    for (auto other : clipsOf (track))
    {
        if (other == &clip || ! sameTake (*other, clip) || ! rangeOf (*other).meets (now))
            continue;

        auto inside = other;

        if (now.a - rangeOf (*other).a > tiny)
            inside = cut (track, *other, now.a);

        if (inside != nullptr && rangeOf (*inside).b - now.b > tiny)
            cut (track, *inside, now.b);

        if (inside != nullptr)
            inside->removeFromParent();
    }

    if (sounded)
    {
        silenceCovered (track, clip);
        joinPieces (track, { std::min (was.a, start), std::max (was.b, end) });
        playUncovered (track, was);
    }

    softenCuts (track);
}

} // namespace room99::comp
