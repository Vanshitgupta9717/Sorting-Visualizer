#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>
#include <sstream>

static float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static float easeInOutQuad(float t)
{
    t = clampf(t, 0.f, 1.f);
    return t < 0.5f ? 2.f * t * t : -1.f + (4.f - 2.f * t) * t;
}

struct Color
{
    Uint8 r, g, b, a;
};
static Color makeColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) { return {r, g, b, a}; }

enum class OpType
{
    Compare,
    Swap,
    Set,
    Done
};
struct Op
{
    OpType type;
    int i = -1, j = -1;
    int value = -1;
};

struct Bar
{
    float x;
    float targetX;
    float h;
    float targetH;
    Color base;
    float w;
    bool highlight = false;
};

struct VisualizerConfig
{
    int width = 1200;
    int height = 630;
    int margin = 40;
    int panelHeight = 120; // control panel height at bottom
    int minBars = 12;
    int maxBars = 260;
    int initBars = 120;
    float swapDuration = 0.22f; // seconds
    float setDuration = 0.16f;  // seconds
    float compareFlash = 0.08f; // seconds
};

enum class Algo
{
    Bubble = 1,
    Insertion = 2,
    Selection = 3,
    Merge = 4,
    Quick = 5,
    Heap = 6,
    Cocktail = 7,
    Shell = 8
};

// ---------------- UI primitives ----------------
struct Button
{
    SDL_Rect rect{};
    std::string label;
    bool hover = false;
    bool active = false;
    bool toggled = false; // for current algorithm
    std::function<void()> onClick;

    void render(SDL_Renderer *r, TTF_Font *font)
    {
        Uint8 br = 30, bg = 35, bb = 45; // base
        if (toggled)
        {
            br = 60;
            bg = 145;
            bb = 220;
        }
        else if (active)
        {
            br = 50;
            bg = 110;
            bb = 180;
        }
        else if (hover)
        {
            br = 45;
            bg = 60;
            bb = 90;
        }
        SDL_SetRenderDrawColor(r, br, bg, bb, 255);
        SDL_RenderFillRect(r, &rect);
        // border
        SDL_SetRenderDrawColor(r, 200, 200, 220, 90);
        SDL_RenderDrawRect(r, &rect);

        if (font)
        {
            SDL_Color fg{235, 240, 245, 255};
            SDL_Surface *s = TTF_RenderUTF8_Blended(font, label.c_str(), fg);
            if (s)
            {
                SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
                int w = 0, h = 0;
                SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
                SDL_Rect dst{rect.x + (rect.w - w) / 2, rect.y + (rect.h - h) / 2, w, h};
                SDL_RenderCopy(r, t, nullptr, &dst);
                SDL_FreeSurface(s);
                SDL_DestroyTexture(t);
            }
        }
    }

    bool hit(int mx, int my) const
    {
        return mx >= rect.x && mx < rect.x + rect.w && my >= rect.y && my < rect.y + rect.h;
    }
};

struct Slider
{
    SDL_Rect track{};
    float minVal = 0.25f, maxVal = 5.0f;
    float value = 1.0f; // current
    bool dragging = false;
    std::string label;

    float knobX() const
    {
        float t = (value - minVal) / (maxVal - minVal);
        return track.x + t * (track.w - 1);
    }

    void render(SDL_Renderer *r, TTF_Font *font, const char *valueText = nullptr)
    {
        // track
        SDL_SetRenderDrawColor(r, 70, 80, 95, 255);
        SDL_RenderFillRect(r, &track);
        // knob
        float kx = knobX();
        SDL_Rect knob{(int)kx - 7, track.y - 6, 14, track.h + 12};
        SDL_SetRenderDrawColor(r, 180, 195, 220, 255);
        SDL_RenderFillRect(r, &knob);
        SDL_SetRenderDrawColor(r, 220, 230, 245, 160);
        SDL_RenderDrawRect(r, &knob);

        if (font)
        {
            std::string title = label;
            if (valueText)
            {
                title += ": ";
                title += valueText;
            }
            SDL_Color fg{225, 230, 235, 255};
            SDL_Surface *s = TTF_RenderUTF8_Blended(font, title.c_str(), fg);
            if (s)
            {
                SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
                int w = 0, h = 0;
                SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
                SDL_Rect dst{track.x, track.y - 24, w, h};
                SDL_RenderCopy(r, t, nullptr, &dst);
                SDL_FreeSurface(s);
                SDL_DestroyTexture(t);
            }
        }
    }

    void setFromMouse(int mx)
    {
        float t = clampf((mx - track.x) / (float)track.w, 0.f, 1.f);
        value = minVal + t * (maxVal - minVal);
    }

    bool hit(int mx, int my) const
    {
        SDL_Rect ext{track.x, track.y - 8, track.w, track.h + 16};
        return mx >= ext.x && mx < ext.x + ext.w && my >= ext.y && my < ext.y + ext.h;
    }
};

// ---------------- Visualizer class ----------------
class SortingVisualizer
{
public:
    SortingVisualizer(const VisualizerConfig &cfg)
        : cfg(cfg), rng(std::random_device{}())
    {
        resetData(cfg.initBars);
    }

    void resetData(int n)
    {
        barCount = std::clamp(n, cfg.minBars, cfg.maxBars);
        data.assign(barCount, 0);
        std::uniform_int_distribution<int> dist(10, 1000);
        for (int i = 0; i < barCount; ++i)
            data[i] = dist(rng);
        originalData = data;
        prepareBars();
        clearOps();
    }

    void shuffle()
    {
        std::shuffle(data.begin(), data.end(), rng);
        originalData = data;
        prepareBars();
        clearOps();
    }

    void setAlgorithm(Algo a)
    {
        algo = a;
        restart();
    }
    Algo getAlgorithm() const { return algo; }

    void restart()
    {
        data = originalData;
        prepareBars();
        clearOps();
        recordAlgorithm();
    }

    void toggleColorMode()
    {
        gradientColors = !gradientColors;
        applyColors();
    }

    void changeBarCountAbsolute(int n)
    {
        n = std::clamp(n, cfg.minBars, cfg.maxBars);
        if (n != barCount)
            resetData(n);
    }

    void changeSpeedAbsolute(float s)
    {
        speed = clampf(s, 0.25f, 5.0f);
    }

    int getBarCount() const { return barCount; }
    float getSpeed() const { return speed; }

    // Playback
    void togglePlay() { playing = !playing; }
    void play() { playing = true; }
    void pause() { playing = false; }
    bool isPlaying() const { return playing; }
    bool step()
    {
        if (currentOpIndex >= (int)ops.size())
            return false;
        startOp(ops[currentOpIndex]);
        consumingStep = true;
        return true;
    }

    void update(float dt)
    {
        if (consumingStep || (playing && !ops.empty()))
        {
            if (!activeOp)
            {
                if (currentOpIndex < (int)ops.size())
                    startOp(ops[currentOpIndex]);
            }
            else
            {
                progress += dt / (activeDuration / speed);
                float t = easeInOutQuad(progress);
                if (activeType == OpType::Swap)
                {
                    Bar &A = bars[activeI], &B = bars[activeJ];
                    A.x = AstartX + (AtargetX - AstartX) * t;
                    B.x = BstartX + (BtargetX - BstartX) * t;
                }
                else if (activeType == OpType::Set)
                {
                    Bar &A = bars[activeI];
                    A.h = AstartH + (AtargetH - AstartH) * t;
                }
                compareTimer -= dt;
                if (progress >= 1.f)
                {
                    finishOp();
                    consumingStep = false;
                }
            }
        }
    }

    void render(SDL_Renderer *r, TTF_Font *font)
    {
        // Background
        SDL_SetRenderDrawColor(r, 10, 12, 16, 255);
        SDL_RenderClear(r);

        // Bars area height excludes control panel
        int barsBottom = cfg.height - cfg.panelHeight;
        // Bars
        for (int i = 0; i < barCount; ++i)
        {
            const Bar &b = bars[i];
            float left = b.x;
            float top = (float)barsBottom - cfg.margin - b.h;
            SDL_FRect rect{left, top, b.w - 1.0f, b.h};
            Uint8 rr = b.base.r, gg = b.base.g, bb = b.base.b, aa = b.base.a;
            if (b.highlight && compareTimer > 0.f)
            {
                rr = 250;
                gg = 230;
                bb = 40;
            }
            SDL_SetRenderDrawColor(r, rr, gg, bb, aa);
            SDL_RenderFillRectF(r, &rect);
        }

        // Divider line above panel
        SDL_SetRenderDrawColor(r, 60, 65, 75, 255);
        SDL_RenderDrawLine(r, 0, barsBottom, cfg.width, barsBottom);

        // Panel background
        SDL_Rect panel{0, barsBottom, cfg.width, cfg.panelHeight};
        SDL_SetRenderDrawColor(r, 20, 24, 30, 255);
        SDL_RenderFillRect(r, &panel);

        // Overlay text (top-left)
        if (font)
        {
            std::ostringstream ss;
            ss << "Algo: " << algoName(algo)
               << " | Bars: " << barCount
               << " | Speed: " << speed << "x"
               << " | Op " << currentOpIndex << "/" << ops.size()
               << (playing ? " | Playing" : " | Paused");
            drawText(r, font, ss.str(), 16, cfg.margin, 10);
        }

        // Render UI elements
        for (auto &b : buttons)
            b.render(r, font);
        speedSlider.render(r, font, speedLabelText().c_str());
        barsSlider.render(r, font, barsLabelText().c_str());

        SDL_RenderPresent(r);
    }

    // Expose UI building
    void buildUI(int panelTop, TTF_Font *font)
    {
        (void)font;
        buttons.clear();
        int x = 16, y = panelTop + 16;
        int btnH = 40, btnW = 116, gap = 10;

        auto makeBtn = [&](const std::string &text, std::function<void()> cb)
        {
            Button b;
            b.rect = SDL_Rect{x, y, btnW, btnH};
            b.label = text;
            b.onClick = cb;
            buttons.push_back(b);
            x += btnW + gap;
        };

        // Play/Pause
        makeBtn("Play/Pause", [this]
                { togglePlay(); });
        makeBtn("Step", [this]
                { step(); });
        makeBtn("Shuffle", [this]
                { shuffle(); restart(); pause(); });
        makeBtn("Gradient", [this]
                { toggleColorMode(); });

        // Algorithm group on second row
        x = 16;
        y = panelTop + 16 + btnH + 8;
        auto algoBtn = [&](const std::string &text, Algo a)
        {
            Button b;
            b.rect = SDL_Rect{x, y, btnW, btnH};
            b.label = text;
            b.onClick = [this, a]
            {
                setAlgorithm(a);
                pause(); // restart & pause for user to press Play
            };
            buttons.push_back(b);
            x += btnW + gap;
        };
        algoBtn("Bubble (1)", Algo::Bubble);
        algoBtn("Insertion (2)", Algo::Insertion);
        algoBtn("Selection (3)", Algo::Selection);
        algoBtn("Merge (4)", Algo::Merge);
        x = 16; // third row for more
        y = panelTop + 16 + 2 * (btnH + 8);
        algoBtn("Quick (5)", Algo::Quick);
        algoBtn("Heap (6)", Algo::Heap);
        algoBtn("Cocktail (7)", Algo::Cocktail);
        algoBtn("Shell (8)", Algo::Shell);

        // Sliders on right
        int rightX = cfg.width - 360;
        speedSlider.track = SDL_Rect{rightX, panelTop + 24, 320, 10};
        speedSlider.minVal = 0.25f;
        speedSlider.maxVal = 5.0f;
        speedSlider.value = speed;
        speedSlider.label = "Speed";
        barsSlider.track = SDL_Rect{rightX, panelTop + 24 + 56, 320, 10};
        barsSlider.minVal = (float)cfg.minBars;
        barsSlider.maxVal = (float)cfg.maxBars;
        barsSlider.value = (float)barCount;
        barsSlider.label = "Bars";
    }

    void updateUIButtonStates()
    {
        for (auto &b : buttons)
        {
            b.toggled = false;
            if (b.label.find("Bubble") != std::string::npos && algo == Algo::Bubble)
                b.toggled = true;
            if (b.label.find("Insertion") != std::string::npos && algo == Algo::Insertion)
                b.toggled = true;
            if (b.label.find("Selection") != std::string::npos && algo == Algo::Selection)
                b.toggled = true;
            if (b.label.find("Merge") != std::string::npos && algo == Algo::Merge)
                b.toggled = true;
            if (b.label.find("Quick") != std::string::npos && algo == Algo::Quick)
                b.toggled = true;
            if (b.label.find("Heap") != std::string::npos && algo == Algo::Heap)
                b.toggled = true;
            if (b.label.find("Cocktail") != std::string::npos && algo == Algo::Cocktail)
                b.toggled = true;
            if (b.label.find("Shell") != std::string::npos && algo == Algo::Shell)
                b.toggled = true;
        }
    }

    // Mouse input for UI
    void handleMouseMove(int mx, int my)
    {
        for (auto &b : buttons)
            b.hover = b.hit(mx, my);
    }
    void handleMouseDown(int mx, int my)
    {
        for (auto &b : buttons)
        {
            b.active = b.hit(mx, my);
            if (b.active && b.onClick)
                b.onClick();
        }
        // Sliders
        if (speedSlider.hit(mx, my))
        {
            speedSlider.dragging = true;
            speedSlider.setFromMouse(mx);
            changeSpeedAbsolute(speedSlider.value);
        }
        if (barsSlider.hit(mx, my))
        {
            barsSlider.dragging = true;
            barsSlider.setFromMouse(mx);
            changeBarCountAbsolute((int)std::round(barsSlider.value));
        }
        updateUIButtonStates();
    }
    void handleMouseUp()
    {
        for (auto &b : buttons)
            b.active = false;
        speedSlider.dragging = false;
        barsSlider.dragging = false;
    }
    void handleMouseDrag(int mx)
    {
        if (speedSlider.dragging)
        {
            speedSlider.setFromMouse(mx);
            changeSpeedAbsolute(speedSlider.value);
        }
        if (barsSlider.dragging)
        {
            barsSlider.setFromMouse(mx);
            changeBarCountAbsolute((int)std::round(barsSlider.value));
        }
    }

    const VisualizerConfig &config() const { return cfg; }

private:
    VisualizerConfig cfg;
    std::mt19937 rng;
    std::vector<int> data, originalData;
    std::vector<Bar> bars;
    int barCount = 0;

    std::vector<Op> ops;
    int currentOpIndex = 0;

    bool playing = false;
    bool activeOp = false;
    bool consumingStep = false;
    OpType activeType = OpType::Done;
    int activeI = -1, activeJ = -1;
    float activeDuration = 0.f;
    float progress = 0.f;
    float compareTimer = 0.f;
    float speed = 1.0f;
    bool gradientColors = true;

    // caches for animations
    float AstartX = 0.f, BstartX = 0.f, AtargetX = 0.f, BtargetX = 0.f;
    float AstartH = 0.f, AtargetH = 0.f;

    Algo algo = Algo::Merge;

    // UI
    std::vector<Button> buttons;
    Slider speedSlider;
    Slider barsSlider;

    void clearOps()
    {
        ops.clear();
        currentOpIndex = 0;
        playing = false;
        activeOp = false;
    }

    int barsBottom() const { return cfg.height - cfg.panelHeight; }

    void prepareBars()
    {
        bars.clear();
        bars.resize(barCount);
        float innerW = (float)cfg.width - 2 * cfg.margin;
        float barW = innerW / (float)barCount;
        float maxVal = 1.f;
        for (int v : data)
            if (v > maxVal)
                maxVal = (float)v;
        float drawAreaH = (float)barsBottom() - cfg.margin; // top origin = margin
        for (int i = 0; i < barCount; ++i)
        {
            float x = (float)cfg.margin + i * barW;
            float h = ((float)data[i] / maxVal) * (drawAreaH - cfg.margin);
            bars[i] = Bar{x, x, h, h, makeColor(120, 180, 255), barW, false};
        }
        applyColors();
    }

    void applyColors()
    {
        if (gradientColors)
        {
            for (int i = 0; i < barCount; ++i)
            {
                float t = (float)i / std::max(1, barCount - 1);
                Uint8 r = (Uint8)(40 + 140 * t);
                Uint8 g = (Uint8)(120 + 100 * (1.f - t));
                Uint8 b = (Uint8)(200 + 40 * std::sin(t * 3.14159f));
                bars[i].base = makeColor(r, g, b);
            }
        }
        else
        {
            for (auto &b : bars)
                b.base = makeColor(180, 200, 220);
        }
    }

    // Recording layer
    void recordAlgorithm()
    {
        std::vector<int> a = data;
        ops.clear();
        switch (algo)
        {
        case Algo::Bubble:
            recordBubble(a);
            break;
        case Algo::Insertion:
            recordInsertion(a);
            break;
        case Algo::Selection:
            recordSelection(a);
            break;
        case Algo::Merge:
            recordMerge(a);
            break;
        case Algo::Quick:
            recordQuick(a);
            break;
        case Algo::Heap:
            recordHeap(a);
            break;
        case Algo::Cocktail:
            recordCocktail(a);
            break;
        case Algo::Shell:
            recordShell(a);
            break;
        }
        ops.push_back({OpType::Done, -1, -1, -1});
    }

    void cmp(int i, int j) { ops.push_back({OpType::Compare, i, j, -1}); }
    void swp(std::vector<int> &a, int i, int j)
    {
        std::swap(a[i], a[j]);
        ops.push_back({OpType::Swap, i, j, -1});
    }
    void set(std::vector<int> &a, int i, int v)
    {
        a[i] = v;
        ops.push_back({OpType::Set, i, -1, v});
    }

    // Algorithms
    void recordBubble(std::vector<int> &a)
    {
        int n = (int)a.size();
        for (int i = 0; i < n - 1; ++i)
            for (int j = 0; j < n - i - 1; ++j)
            {
                cmp(j, j + 1);
                if (a[j] > a[j + 1])
                    swp(a, j, j + 1);
            }
    }
    void recordInsertion(std::vector<int> &a)
    {
        int n = (int)a.size();
        for (int i = 1; i < n; ++i)
        {
            int key = a[i], j = i - 1;
            while (j >= 0 && (cmp(j, j + 1), a[j] > key))
            {
                set(a, j + 1, a[j]);
                --j;
            }
            set(a, j + 1, key);
        }
    }
    void recordSelection(std::vector<int> &a)
    {
        int n = (int)a.size();
        for (int i = 0; i < n - 1; ++i)
        {
            int m = i;
            for (int j = i + 1; j < n; ++j)
            {
                cmp(m, j);
                if (a[j] < a[m])
                    m = j;
            }
            if (m != i)
                swp(a, i, m);
        }
    }
    void mergeRec(std::vector<int> &a, int l, int m, int r)
    {
        int n1 = m - l + 1, n2 = r - m;
        std::vector<int> L(n1), R(n2);
        for (int i = 0; i < n1; ++i)
            L[i] = a[l + i];
        for (int j = 0; j < n2; ++j)
            R[j] = a[m + 1 + j];
        int i = 0, j = 0, k = l;
        while (i < n1 && j < n2)
        {
            cmp(l + i, m + 1 + j);
            if (L[i] <= R[j])
                set(a, k++, L[i++]);
            else
                set(a, k++, R[j++]);
        }
        while (i < n1)
            set(a, k++, L[i++]);
        while (j < n2)
            set(a, k++, R[j++]);
    }
    void mergeSortRec(std::vector<int> &a, int l, int r)
    {
        if (l >= r)
            return;
        int m = l + (r - l) / 2;
        mergeSortRec(a, l, m);
        mergeSortRec(a, m + 1, r);
        mergeRec(a, l, m, r);
    }
    void recordMerge(std::vector<int> &a) { mergeSortRec(a, 0, (int)a.size() - 1); }
    int partitionQuick(std::vector<int> &a, int low, int high)
    {
        int pivot = a[high];
        int i = low;
        for (int j = low; j < high; ++j)
        {
            cmp(j, high);
            if (a[j] <= pivot)
            {
                if (i != j)
                    swp(a, i, j);
                ++i;
            }
        }
        if (i != high)
            swp(a, i, high);
        return i;
    }
    void quickRec(std::vector<int> &a, int low, int high)
    {
        if (low < high)
        {
            int p = partitionQuick(a, low, high);
            quickRec(a, low, p - 1);
            quickRec(a, p + 1, high);
        }
    }
    void recordQuick(std::vector<int> &a) { quickRec(a, 0, (int)a.size() - 1); }
    void heapify(std::vector<int> &a, int n, int i)
    {
        int largest = i, l = 2 * i + 1, r = 2 * i + 2;
        if (l < n)
        {
            cmp(largest, l);
            if (a[l] > a[largest])
                largest = l;
        }
        if (r < n)
        {
            cmp(largest, r);
            if (a[r] > a[largest])
                largest = r;
        }
        if (largest != i)
        {
            swp(a, i, largest);
            heapify(a, n, largest);
        }
    }
    void recordHeap(std::vector<int> &a)
    {
        int n = (int)a.size();
        for (int i = n / 2 - 1; i >= 0; --i)
            heapify(a, n, i);
        for (int i = n - 1; i > 0; --i)
        {
            swp(a, 0, i);
            heapify(a, i, 0);
        }
    }
    void recordCocktail(std::vector<int> &a)
    {
        int start = 0, end = (int)a.size() - 1;
        bool swapped = true;
        while (swapped)
        {
            swapped = false;
            for (int i = start; i < end; ++i)
            {
                cmp(i, i + 1);
                if (a[i] > a[i + 1])
                {
                    swp(a, i, i + 1);
                    swapped = true;
                }
            }
            if (!swapped)
                break;
            swapped = false;
            --end;
            for (int i = end - 1; i >= start; --i)
            {
                cmp(i, i + 1);
                if (a[i] > a[i + 1])
                {
                    swp(a, i, i + 1);
                    swapped = true;
                }
            }
            ++start;
        }
    }
    void recordShell(std::vector<int> &a)
    {
        int n = (int)a.size();
        for (int gap = n / 2; gap > 0; gap /= 2)
        {
            for (int i = gap; i < n; ++i)
            {
                int temp = a[i], j = i;
                while (j >= gap && (cmp(j - gap, j), a[j - gap] > temp))
                {
                    set(a, j, a[j - gap]);
                    j -= gap;
                }
                set(a, j, temp);
            }
        }
    }

    // Playback helpers
    void startOp(const Op &op)
    {
        activeOp = true;
        activeType = op.type;
        progress = 0.f;
        if (op.type == OpType::Compare)
        {
            compareTimer = cfg.compareFlash / speed;
            for (auto &b : bars)
                b.highlight = false;
            if (op.i >= 0 && op.i < barCount)
                bars[op.i].highlight = true;
            if (op.j >= 0 && op.j < barCount)
                bars[op.j].highlight = true;
            activeDuration = cfg.compareFlash;
        }
        else if (op.type == OpType::Swap)
        {
            activeI = op.i;
            activeJ = op.j;
            Bar &A = bars[activeI], &B = bars[activeJ];
            AstartX = A.x;
            BstartX = B.x;
            AtargetX = B.targetX;
            BtargetX = A.targetX;
            activeDuration = cfg.swapDuration;
        }
        else if (op.type == OpType::Set)
        {
            activeI = op.i;
            activeJ = -1;
            Bar &A = bars[activeI];
            AstartH = A.h;
            AtargetH = valueToHeight(op.value);
            activeDuration = cfg.setDuration;
        }
        else
        {
            activeDuration = 0.4f;
        }
    }
    void finishOp()
    {
        const Op &op = ops[currentOpIndex];
        if (op.type == OpType::Swap)
        {
            Bar &A = bars[activeI], &B = bars[activeJ];
            A.x = AtargetX;
            B.x = BtargetX;
            std::swap(A.targetX, B.targetX);
            std::swap(bars[activeI], bars[activeJ]);
        }
        else if (op.type == OpType::Set)
        {
            Bar &A = bars[activeI];
            A.h = AtargetH;
        }
        activeOp = false;
        ++currentOpIndex;
    }

    float valueToHeight(int v) const
    {
        int maxv = 1;
        for (int x : data)
            if (x > maxv)
                maxv = x;
        float drawAreaH = (float)barsBottom() - cfg.margin;
        return ((float)v / (float)maxv) * (drawAreaH - cfg.margin);
    }

    const char *algoName(Algo a) const
    {
        switch (a)
        {
        case Algo::Bubble:
            return "Bubble";
        case Algo::Insertion:
            return "Insertion";
        case Algo::Selection:
            return "Selection";
        case Algo::Merge:
            return "Merge";
        case Algo::Quick:
            return "Quick";
        case Algo::Heap:
            return "Heap";
        case Algo::Cocktail:
            return "Cocktail";
        case Algo::Shell:
            return "Shell";
        default:
            return "?";
        }
    }

    std::string speedLabelText() const
    {
        std::ostringstream ss;
        ss.setf(std::ios::fixed);
        ss.precision(2);
        ss << speed << "x";
        return ss.str();
    }
    std::string barsLabelText() const
    {
        std::ostringstream ss;
        ss << (int)barsSlider.value;
        return ss.str();
    }

    void drawText(SDL_Renderer *r, TTF_Font *font, const std::string &text, int px, int x, int y)
    {
        (void)px;
        SDL_Color fg{230, 235, 240, 255};
        SDL_Surface *s = TTF_RenderUTF8_Blended(font, text.c_str(), fg);
        if (!s)
            return;
        SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
        SDL_FreeSurface(s);
        if (!t)
            return;
        int w = 0, h = 0;
        SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(r, t, nullptr, &dst);
        SDL_DestroyTexture(t);
    }

public:
    // expose to main for UI build
    std::vector<Button> &uiButtons() { return buttons; }
    Slider &uiSpeedSlider() { return speedSlider; }
    Slider &uiBarsSlider() { return barsSlider; }
};

// ------------------------------ Main -------------------------------
int main(int argc, char **argv)
{
    VisualizerConfig cfg;
    if (argc >= 2)
        cfg.width = std::stoi(argv[1]);
    if (argc >= 3)
        cfg.height = std::stoi(argv[2]);
    if (argc >= 4)
        cfg.initBars = std::stoi(argv[3]);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0)
    {
        SDL_Log("SDL_Init Error: %s", SDL_GetError());
        return 1;
    }
    if (TTF_Init() != 0)
    {
        SDL_Log("TTF_Init Error: %s", TTF_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "SDL2 Sorting Visualizer — Clickable UI",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        cfg.width, cfg.height, SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win)
    {
        SDL_Log("CreateWindow Error: %s", SDL_GetError());
        return 1;
    }

    SDL_Renderer *ren = SDL_CreateRenderer(
        win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren)
    {
        SDL_Log("CreateRenderer Error: %s", SDL_GetError());
        return 1;
    }

    // Fonts (macOS-first, with fallbacks)
    TTF_Font *font = nullptr;
    const char *candidates[] = {
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/SFNS.ttf",
        "/Library/Fonts/Arial Unicode.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"};
    for (const char *path : candidates)
    {
        font = TTF_OpenFont(path, 16);
        if (font)
            break;
    }
    if (!font)
    {
        SDL_Log("Could not load a font; UI text will be missing.");
    }

    SortingVisualizer vis(cfg);
    vis.restart();

    // Build UI
    int panelTop = cfg.height - cfg.panelHeight;
    vis.buildUI(panelTop, font);
    vis.updateUIButtonStates();

    bool quit = false;
    bool mouseDown = false;
    Uint64 prev = SDL_GetPerformanceCounter();
    const double freq = (double)SDL_GetPerformanceFrequency();

    while (!quit)
    {
        // Events
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (e.type == SDL_QUIT)
                quit = true;

            if (e.type == SDL_MOUSEMOTION)
            {
                int mx = e.motion.x, my = e.motion.y;
                vis.handleMouseMove(mx, my);
                if (mouseDown)
                    vis.handleMouseDrag(mx);
            }
            if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT)
            {
                mouseDown = true;
                vis.handleMouseDown(e.button.x, e.button.y);
            }
            if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT)
            {
                mouseDown = false;
                vis.handleMouseUp();
            }

            if (e.type == SDL_KEYDOWN)
            {
                SDL_Keycode k = e.key.keysym.sym;
                if (k == SDLK_ESCAPE || k == SDLK_q)
                    quit = true;
                else if (k == SDLK_SPACE)
                {
                    vis.togglePlay();
                }
                else if (k == SDLK_s)
                {
                    vis.step();
                }
                else if (k == SDLK_r)
                {
                    vis.shuffle();
                    vis.restart();
                    vis.pause();
                }
                else if (k == SDLK_c)
                {
                    vis.toggleColorMode();
                }
                else if (k == SDLK_1)
                {
                    vis.setAlgorithm(Algo::Bubble);
                    vis.pause();
                }
                else if (k == SDLK_2)
                {
                    vis.setAlgorithm(Algo::Insertion);
                    vis.pause();
                }
                else if (k == SDLK_3)
                {
                    vis.setAlgorithm(Algo::Selection);
                    vis.pause();
                }
                else if (k == SDLK_4)
                {
                    vis.setAlgorithm(Algo::Merge);
                    vis.pause();
                }
                else if (k == SDLK_5)
                {
                    vis.setAlgorithm(Algo::Quick);
                    vis.pause();
                }
                else if (k == SDLK_6)
                {
                    vis.setAlgorithm(Algo::Heap);
                    vis.pause();
                }
                else if (k == SDLK_7)
                {
                    vis.setAlgorithm(Algo::Cocktail);
                    vis.pause();
                }
                else if (k == SDLK_8)
                {
                    vis.setAlgorithm(Algo::Shell);
                    vis.pause();
                }
                else if (k == SDLK_RIGHT)
                {
                    vis.changeSpeedAbsolute(std::min(5.0f, vis.getSpeed() * 1.15f));
                }
                else if (k == SDLK_LEFT)
                {
                    vis.changeSpeedAbsolute(std::max(0.25f, vis.getSpeed() / 1.15f));
                }
                else if (k == SDLK_UP)
                {
                    vis.changeBarCountAbsolute(vis.getBarCount() + 6);
                }
                else if (k == SDLK_DOWN)
                {
                    vis.changeBarCountAbsolute(vis.getBarCount() - 6);
                }
                vis.updateUIButtonStates();
                // keep sliders in sync with keyboard changes
                vis.uiSpeedSlider().value = vis.getSpeed();
                vis.uiBarsSlider().value = (float)vis.getBarCount();
            }
        }

        Uint64 now = SDL_GetPerformanceCounter();
        double dt = (double)(now - prev) / freq;
        prev = now;
        if (dt > 0.25)
            dt = 0.25;

        vis.update((float)dt);
        vis.render(ren, font);
        vis.updateUIButtonStates();
    }

    if (font)
        TTF_CloseFont(font);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
