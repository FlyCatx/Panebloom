// 功能：小游戏内置组件（骰子、2048、扫雷、井字棋）。规则与状态保存在
// widget->settings_json；渲染只读取状态，不执行动画循环或全局快捷键。

#include "widget/widget_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <numeric>
#include <vector>

#include "common/json.h"
#include "cJSON.h"
#include "i18n/localization.h"

namespace dw::widget {
namespace {

std::mt19937& Rng() {
  static std::mt19937 engine{std::random_device{}()};
  return engine;
}

int RandomInt(int minimum, int maximum) {
  std::uniform_int_distribution<int> distribution(minimum, maximum);
  return distribution(Rng());
}

std::vector<int> IntArray(const cJSON* root, const char* key, size_t expected,
                          int fallback = 0) {
  std::vector<int> values(expected, fallback);
  const cJSON* array = root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
  if (!array || !cJSON_IsArray(array)) return values;
  const int count = std::min<int>(static_cast<int>(expected), cJSON_GetArraySize(array));
  for (int i = 0; i < count; ++i) {
    const cJSON* item = cJSON_GetArrayItem(array, i);
    if (cJSON_IsNumber(item)) values[static_cast<size_t>(i)] = static_cast<int>(item->valuedouble);
  }
  return values;
}

void SetIntArray(cJSON* root, const char* key, const std::vector<int>& values) {
  cJSON_DeleteItemFromObjectCaseSensitive(root, key);
  cJSON* array = cJSON_AddArrayToObject(root, key);
  for (int value : values) cJSON_AddItemToArray(array, cJSON_CreateNumber(value));
}

int GetInt(const cJSON* root, const char* key, int fallback) {
  const cJSON* item = root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
  return item && cJSON_IsNumber(item) ? static_cast<int>(item->valuedouble) : fallback;
}

bool GetBool(const cJSON* root, const char* key, bool fallback) {
  const cJSON* item = root ? cJSON_GetObjectItemCaseSensitive(root, key) : nullptr;
  return item && cJSON_IsBool(item) ? cJSON_IsTrue(item) != 0 : fallback;
}

bool ParseRoot(const config::Widget& widget, json::Document* document, std::string* error) {
  const std::string input = widget.settings_json.empty() ? "{}" : widget.settings_json;
  if (!json::Document::Parse(input, json::Limits{}, document, error)) return false;
  return document->root() && cJSON_IsObject(document->root());
}

// ---- 骰子 ----
BuildResult BuildDice(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!ParseRoot(*context.widget, &document, &error)) return result;
  cJSON* root = document.root();
  const int count = std::clamp(GetInt(root, "count", 2), 1, 6);
  const int sides = std::clamp(GetInt(root, "sides", 6), 2, 100);
  const std::vector<int> last = IntArray(root, "last", static_cast<size_t>(count));
  if (context.height < 100) {
    const int sum = std::accumulate(last.begin(), last.end(), 0);
    const double inset = CardInset(context);
    const double width = context.width - inset * 2;
    const double button_height = 20;
    const double top = context.height - inset - button_height;
    AddCardText(&result, context, inset, inset, width, top - inset,
                sum > 0 ? std::to_string(sum) : std::to_string(count) + "d" + std::to_string(sides),
                22, 650, ThemeText(context), "center");
    AddRoundRect(&result.scene, inset, top, width, button_height, 6, RGBA(0x3B82F63A));
    const std::string label = i18n::T(i18n::S::kDiceRoll);
    AddCardText(&result, context, inset, top, width, button_height, label, 11, 600,
                ThemeText(context), "center");
    AddHit(&result, inset, top, width, button_height, "dice.roll", label);
    return result;
  }
  const double padding = 12.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeDice),
                                  std::to_string(count) + "d" + std::to_string(sides));
  const double available = std::max(1., context.height - header - 54);
  int columns = 1;
  double cell = 0;
  for(int n=1;n<=count;++n) {
    int lines=(count+n-1)/n;
    double size=std::min((context.width-2*padding-6*(n-1))/n,(available-6*(lines-1))/lines);
    if(size>cell){cell=size;columns=n;}
  }
  const int rows=(count+columns-1)/columns;
  int sum=0;
  for(int i=0;i<count;++i){
    int row=i/columns, inRow=std::min(columns,count-row*columns);
    double x=(context.width-inRow*(cell+6)+6)/2+(i%columns)*(cell+6);
    double y=header+(available-rows*(cell+6)+6)/2+row*(cell+6);
    AddRoundRect(&result.scene, x, y, cell, cell, cell * 0.24, RGBA(0xEEEEF4EC));
    std::string face = "?";
    if (i < static_cast<int>(last.size()) && last[static_cast<size_t>(i)] > 0) {
      face = std::to_string(last[static_cast<size_t>(i)]);
      sum += last[static_cast<size_t>(i)];
    }
    if (sides == 6 && face != "?") {
      const int n = last[static_cast<size_t>(i)];
      const auto dot = [&](int col, int line) {
        AddCircle(&result.scene, x + cell * (.5 + col * .265), y + cell * (.5 + line * .265),
                  cell * .075, n == 1 ? RGBA(0xE8484AFF) : RGBA(0x222635FF));
      };
      if (n % 2) dot(0, 0);
      if (n >= 2) {
        dot(-1, -1);
        dot(1, 1);
      }
      if (n >= 4) {
        dot(-1, 1);
        dot(1, -1);
      }
      if (n == 6) {
        dot(-1, 0);
        dot(1, 0);
      }
    } else {
      AddText(&result.scene, x, y, cell, cell, face, cell * .44, 650, RGBA(0x222635FF), "center");
    }
  }
  if (count > 1 && last.front() > 0) {
    AddText(&result.scene, padding, context.height - 52, context.width - 2 * padding, 16,
            std::string(i18n::T(i18n::S::kGameScore)) + "  " + std::to_string(sum), 10, 400,
            ThemeMuted(context), "center");
  }
  AddRoundRect(&result.scene, padding, context.height - 36, context.width - 2 * padding, 28,
               8, RGBA(0x3B82F63A));
  AddText(&result.scene, padding, context.height - 31, context.width - 2 * padding, 18,
          i18n::T(i18n::S::kDiceRoll), 11, 600, ThemeText(context), "center");
  AddHit(&result, padding, context.height - 36, context.width - 2 * padding, 28, "dice.roll",
         i18n::T(i18n::S::kDiceRoll));
  return result;
}

// ---- 2048 ----
std::vector<int> SlideLine(const std::vector<int>& line, bool reverse, bool* changed,
                           int* gained) {
  std::vector<int> values;
  for (int value : line) {
    if (value > 0) values.push_back(value);
  }
  if (reverse) std::reverse(values.begin(), values.end());
  std::vector<int> merged;
  for (size_t i = 0; i < values.size(); ++i) {
    if (i + 1 < values.size() && values[i] == values[i + 1]) {
      const int value = std::min(values[i] * 2, 1 << 20);
      merged.push_back(value);
      *gained += value;
      ++i;
    } else {
      merged.push_back(values[i]);
    }
  }
  merged.resize(4, 0);
  if (reverse) std::reverse(merged.begin(), merged.end());
  if (merged != line) *changed = true;
  return merged;
}

bool Move2048(std::vector<int>* board, int direction, int* gained) {
  bool changed = false;
  for (int index = 0; index < 4; ++index) {
    std::vector<int> line;
    for (int i = 0; i < 4; ++i) {
      const int cell = direction < 2 ? index * 4 + i : i * 4 + index;
      line.push_back((*board)[static_cast<size_t>(cell)]);
    }
    const bool reverse = direction == 1 || direction == 3;
    const std::vector<int> moved = SlideLine(line, reverse, &changed, gained);
    for (int i = 0; i < 4; ++i) {
      const int cell = direction < 2 ? index * 4 + i : i * 4 + index;
      (*board)[static_cast<size_t>(cell)] = moved[static_cast<size_t>(i)];
    }
  }
  return changed;
}

void Spawn2048(std::vector<int>* board) {
  std::vector<int> empty;
  for (int i = 0; i < 16; ++i) {
    if ((*board)[static_cast<size_t>(i)] == 0) empty.push_back(i);
  }
  if (empty.empty()) return;
  const int cell = empty[static_cast<size_t>(RandomInt(0, static_cast<int>(empty.size()) - 1))];
  (*board)[static_cast<size_t>(cell)] = RandomInt(0, 9) == 0 ? 4 : 2;
}

bool Has2048Move(const std::vector<int>& board) {
  for (int i = 0; i < 16; ++i) {
    if (board[static_cast<size_t>(i)] == 0) return true;
    const int column = i % 4;
    const int row = i / 4;
    if (column + 1 < 4 && board[static_cast<size_t>(i)] == board[static_cast<size_t>(i + 1)]) {
      return true;
    }
    if (row + 1 < 4 && board[static_cast<size_t>(i)] == board[static_cast<size_t>(i + 4)]) {
      return true;
    }
  }
  return false;
}

scene::Color TileColor(int value) {
  switch (value) {
    case 2: return RGBA(0xEEE4DAFF);
    case 4: return RGBA(0xEDE0C8FF);
    case 8: return RGBA(0xF2B179FF);
    case 16: return RGBA(0xF59563FF);
    case 32: return RGBA(0xF67C5FFF);
    case 64: return RGBA(0xF65E3BFF);
    case 128: return RGBA(0xEDCF72FF);
    case 256: return RGBA(0xEDCC61FF);
    case 512: return RGBA(0xEDC850FF);
    case 1024: return RGBA(0xEDC53FFF);
    case 2048: return RGBA(0xEDC22EFF);
    default: return RGBA(0x3C3A32FF);
  }
}

BuildResult Build2048(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!ParseRoot(*context.widget, &document, &error)) return result;
  cJSON* root = document.root();
  std::vector<int> board = IntArray(root, "board", 16);
  const bool started = std::any_of(board.begin(), board.end(), [](int value) { return value > 0; });
  const bool won = GetBool(root, "won", false);
  const bool lost = GetBool(root, "lost", false);
  const int score = GetInt(root, "score", 0);
  const double padding = 10.0;
  AddCardText(&result, context, padding, 8, context.width - 70, 22,
              "2048 · " + std::to_string(score), 12, 600, ThemeText(context));
  const double header = 34;
  const double board_size = std::min(context.width - 2 * padding,
                                     context.height - header - 30);
  const double tile = (board_size - 5 * 4.0) / 4.0;
  const double left = (context.width - board_size) / 2.0;
  const double top = header;
  AddRoundRect(&result.scene, left, top, board_size, board_size, 12, RGBA(0x88786670));
  for (int i = 0; i < 16; ++i) {
    const int value = board[static_cast<size_t>(i)];
    const double x = left + 4 + (i % 4) * (tile + 4);
    const double y = top + 4 + (i / 4) * (tile + 4);
    AddRoundRect(&result.scene, x, y, tile, tile, tile * .19,
                 value > 0 ? TileColor(value) : RGBA(0xFFFFFF10));
    if (value > 0) {
      AddText(&result.scene, x, y + tile * 0.26, tile, tile * 0.5, std::to_string(value),
              value >= 1000 ? tile * 0.24 : (value >= 100 ? tile * 0.3 : tile * 0.38), 700,
              value <= 4 ? RGBA(0x333333FF) : RGBA(0xFFFFFFFF), "center");
    }
  }
  if (won || lost) {
    AddRoundRect(&result.scene, left, top + board_size / 2 - 20, board_size, 40, 8,
                 RGBA(0x000000C0));
    AddText(&result.scene, left, top + board_size / 2 - 14, board_size, 28,
            won ? i18n::T(i18n::S::kGameWon) : i18n::T(i18n::S::kGameLost), 16, 600,
            RGBA(0xFFFFFFFF), "center");
  }
  if (started && !lost) {
    const char* labels[] = {"←", "↑", "↓", "→"};
    const char* actions[] = {"g2048.left", "g2048.up", "g2048.down", "g2048.right"};
    const double width = (context.width - padding * 2 - 12) / 4;
    for (int index = 0; index < 4; ++index) {
      const double x = padding + index * (width + 4);
      const double y = context.height - 24;
      AddRoundRect(&result.scene, x, y, width, 20, 5, RGBA(0x3B82F630));
      AddCardText(&result, context, x, y, width, 20, labels[index], 13, 600,
                  ThemeText(context), "center");
      AddHit(&result, x, y, width, 20, actions[index], labels[index]);
    }
  }
  AddRoundRect(&result.scene, context.width - 56, padding, 46, 22, 6, RGBA(0xFFFFFF14));
  AddText(&result.scene, context.width - 56, padding + 3, 46, 16,
          i18n::T(i18n::S::kGameRestart), 9, 400, ThemeText(context), "center");
  AddHit(&result, context.width - 56, padding, 46, 22, "g2048.new",
         i18n::T(i18n::S::kGameRestart));
  return result;
}

// ---- 扫雷 ----
struct Mines {
  int width = 8;
  int height = 8;
  int count = 10;
  std::vector<int> mines;
  std::vector<int> revealed;
  std::vector<int> flags;
  bool started = false;
  bool over = false;
  bool won = false;
  bool flag_mode = false;
};

Mines ReadMines(const cJSON* root) {
  Mines state;
  const bool dense = GetInt(root, "difficulty", 0) == 1;
  state.width = dense ? 16 : 8;
  state.height = dense ? 16 : 8;
  state.count = dense ? 48 : 10;
  const int width = GetInt(root, "width", state.width);
  const int height = GetInt(root, "height", state.height);
  state.width = width >= 6 && width <= 24 ? width : state.width;
  state.height = height >= 6 && height <= 24 ? height : state.height;
  state.mines = IntArray(root, "mines", static_cast<size_t>(state.width) * state.height);
  state.revealed = IntArray(root, "revealed", static_cast<size_t>(state.width) * state.height);
  state.flags = IntArray(root, "flags", static_cast<size_t>(state.width) * state.height);
  state.count = std::clamp(GetInt(root, "mine_count", state.count), 1,
                           state.width * state.height - 9);
  state.started = GetBool(root, "started", false);
  state.over = GetBool(root, "over", false);
  state.won = GetBool(root, "won", false);
  state.flag_mode = GetBool(root, "flag_mode", false);
  return state;
}

int NeighborMines(const Mines& state, int x, int y) {
  int count = 0;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (!dx && !dy) continue;
      const int nx = x + dx;
      const int ny = y + dy;
      if (nx < 0 || ny < 0 || nx >= state.width || ny >= state.height) continue;
      count += state.mines[static_cast<size_t>(ny) * state.width + nx];
    }
  }
  return count;
}

BuildResult BuildMinesweeper(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!ParseRoot(*context.widget, &document, &error)) return result;
  Mines state = ReadMines(document.root());
  const double padding = 8.0;
  const double header = 34;
  AddCardText(&result, context, padding, 6, context.width - 86, 24,
              i18n::T(i18n::S::kTypeMinesweeper), 12, 600, ThemeText(context));
  const double cell_size =
      std::min((context.width - 2 * padding) / state.width,
               (context.height - header - 12) / state.height);
  if (cell_size < 8.0) {
    const double width = context.width - 2 * padding;
    const std::string label = i18n::T(i18n::S::kPropGridSize) + std::string(" 4\u00d74");
    AddRoundRect(&result.scene, padding, header, width, 25, 6, RGBA(0x3B82F630));
    AddCardText(&result, context, padding, header, width, 25, label, 11, 600,
                ThemeText(context), "center");
    AddHit(&result, padding, header, width, 25, "game.expand", label);
    return result;
  }
  const double left = (context.width - state.width * cell_size) / 2.0;
  for (int y = 0; y < state.height; ++y) {
    for (int x = 0; x < state.width; ++x) {
      const size_t index = static_cast<size_t>(y) * state.width + x;
      const double cx = left + x * cell_size;
      const double cy = header + y * cell_size;
      const bool revealed = state.revealed[index] != 0;
      const bool flagged = state.flags[index] != 0;
      AddRoundRect(&result.scene, cx + .6, cy + .6, cell_size - 1.2, cell_size - 1.2,
                   cell_size * .17, RGBA(revealed ? 0x80808015 : 0x8799B268));
      const bool mine = revealed && state.mines[index];
      if (mine || (!revealed && flagged)) {
        AddSvgIcon(&result.scene, cx + cell_size * 0.2, cy + cell_size * 0.2,
                   cell_size * 0.6, cell_size * 0.6, mine ? "mine" : "flag",
                   mine ? RGBA(0xEF4444FF) : ThemeText(context));
      } else if (revealed) {
        const int adjacent = NeighborMines(state, x, y);
        constexpr uint32_t kColors[] = {0x3B82F6FF, 0x22C55EFF, 0xEF4444FF, 0x8B5CF6FF,
                                        0xEAB308FF, 0x06B6D4FF, 0xF97316FF, 0xEC4899FF};
        if (adjacent > 0) {
          AddText(&result.scene, cx, cy + cell_size * 0.18, cell_size, cell_size * 0.7,
                  std::to_string(adjacent), cell_size * 0.5, 700, RGBA(kColors[adjacent - 1]),
                  "center");
        }
      }
      if (!state.over && !revealed) {
        const std::string coordinate = std::to_string(x) + "," + std::to_string(y);
        AddHit(&result, cx, cy, cell_size, cell_size, "mine.cell:" + coordinate,
               std::to_string(x + 1) + ", " + std::to_string(y + 1));
      }
    }
  }
  if (state.over) {
    AddRoundRect(&result.scene, left, header + state.height * cell_size / 2 - 18,
                 state.width * cell_size, 36, 8, RGBA(0x000000C0));
    AddText(&result.scene, left, header + state.height * cell_size / 2 - 12,
            state.width * cell_size, 24,
            state.won ? i18n::T(i18n::S::kGameWon) : i18n::T(i18n::S::kGameLost), 14, 600,
            RGBA(0xFFFFFFFF), "center");
  }
  AddHit(&result, context.width - 88, padding, 36, 20, "mine.mode", i18n::T(i18n::S::kTodoWindowFlagged));
  AddHit(&result, context.width - 46, padding, 42, 20, "mine.new",
         i18n::T(i18n::S::kGameRestart));
  AddSvgIcon(&result.scene, context.width - 77, padding + 3, 14, 14, "flag",
             state.flag_mode ? ThemeAccent(context) : ThemeMuted(context));
  AddSvgIcon(&result.scene, context.width - 32, padding + 3, 14, 14, "refresh",
             ThemeMuted(context));
  return result;
}

// ---- 井字棋 ----
int TicWinner(const std::vector<int>& board) {
  static const int kLines[8][3] = {{0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6},
                                   {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6}};
  for (const auto& line : kLines) {
    const int a = board[static_cast<size_t>(line[0])];
    if (a && a == board[static_cast<size_t>(line[1])] &&
        a == board[static_cast<size_t>(line[2])]) {
      return a;
    }
  }
  return 0;
}

int TicAiMove(std::vector<int> board, int ai) {
  constexpr int order[]={4,0,2,6,8,1,3,5,7};
  auto search=[&](auto&& self,int player,int depth,int low,int high)->int {
    if(int winner=TicWinner(board)) return winner==ai ? 10-depth : depth-10;
    int best=player==ai?-20:20;
    for(int i:order) if(!board[i]){
      board[i]=player;
      int score=self(self,3-player,depth+1,low,high);
      board[i]=0;
      if(player==ai) low=std::max(low,best=std::max(best,score));
      else high=std::min(high,best=std::min(best,score));
      if(low>=high) break;
    }
    return best==20||best==-20?0:best;
  };
  int move=-1,best=-20;
  for(int i:order) if(!board[i]){
    board[i]=ai;
    int score=search(search,3-ai,1,best,20);
    board[i]=0;
    if(score>best){best=score;move=i;}
  }
  return move;
}

BuildResult BuildTicTacToe(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  json::Document document;
  std::string error;
  if (!ParseRoot(*context.widget, &document, &error)) return result;
  cJSON* root = document.root();
  std::vector<int> board = IntArray(root, "board", 9);
  int turn = GetInt(root, "turn", 1);
  const bool vs_ai = GetBool(root, "vs_ai", true);
  int winner = TicWinner(board);
  const bool full = std::none_of(board.begin(), board.end(), [](int value) { return value == 0; });
  const double padding = 12.0;
  const std::string state=winner?(winner==1?"X":"O"):(full?i18n::T(i18n::S::kTicTacToeDraw):(turn==1?"X":"O"));
  const double header=38;
  const double labelWidth=context.width-padding-(winner||full?60:padding);
  AddCardText(&result,context,padding,10,labelWidth,22,
              labelWidth>=90?std::string(i18n::T(i18n::S::kTypeTicTacToe))+" · "+state:state,
              12,600,ThemeText(context),"left");
  const double size = std::min(context.width - 2 * padding, context.height - header - 12);
  const double cell = (size - 8) / 3.0;
  const double left = (context.width - size) / 2.0;
  for (int i = 0; i < 9; ++i) {
    const double x = left + (i % 3) * (cell + 4);
    const double y = header + (i / 3) * (cell + 4);
    if (i % 3) AddLine(&result.scene, x - 2, y, x - 2, y + cell, 1.5, ThemeMuted(context));
    if (i >= 3) AddLine(&result.scene, x, y - 2, x + cell, y - 2, 1.5, ThemeMuted(context));
    const int value = board[static_cast<size_t>(i)];
    if (value != 0) {
      AddText(&result.scene, x, y + cell * 0.16, cell, cell * 0.68,
              value == 1 ? "X" : "O", cell * 0.56, 700,
              value == 1 ? ThemeAccent(context) : RGBA(0xF59E0BFF), "center");
    } else if (!winner && !full && !(vs_ai && turn == 2)) {
      AddHit(&result, x, y, cell, cell, "ttt.cell:" + std::to_string(i),
             std::to_string(i % 3 + 1) + ", " + std::to_string(i / 3 + 1));
    }
  }
  if (winner || full) {
    const double x = context.width - 54;
    const std::string label = i18n::T(i18n::S::kGameRestart);
    AddRoundRect(&result.scene, x, 10, 44, 22, 6, RGBA(0x3B82F630));
    AddCardText(&result, context, x, 10, 44, 22, label, 10, 600, ThemeText(context), "center");
    AddHit(&result, x, 10, 44, 22, "ttt.new", label);
  }
  return result;
}

}  // namespace

BuildResult BuildGameWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kDice: return BuildDice(context);
    case config::WidgetType::kGame2048: return Build2048(context);
    case config::WidgetType::kMinesweeper: return BuildMinesweeper(context);
    case config::WidgetType::kTicTacToe: return BuildTicTacToe(context);
    default: return BuildResult{};
  }
}

bool ApplyGameAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  json::Document document;
  std::string parse_error;
  if (!ParseRoot(*widget, &document, &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  cJSON* root = document.root();
  if (widget->type == config::WidgetType::kDice) {
    if (action != "dice.roll") return false;
    const int count = std::clamp(GetInt(root, "count", 2), 1, 6);
    const int sides = std::clamp(GetInt(root, "sides", 6), 2, 100);
    std::vector<int> last;
    for (int i = 0; i < count; ++i) last.push_back(RandomInt(1, sides));
    SetIntArray(root, "last", last);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (widget->type == config::WidgetType::kGame2048) {
    std::vector<int> board = IntArray(root, "board", 16);
    if (std::all_of(board.begin(), board.end(), [](int value) { return value == 0; })) {
      Spawn2048(&board);
      Spawn2048(&board);
    }
    int score = GetInt(root, "score", 0);
    bool won = GetBool(root, "won", false);
    bool lost = GetBool(root, "lost", false);
    if (action == "g2048.new") {
      board.assign(16, 0);
      Spawn2048(&board);
      Spawn2048(&board);
      score = 0;
      won = false;
      lost = false;
    } else {
      int direction = -1;
      if (action == "g2048.left") direction = 0;
      if (action == "g2048.right") direction = 1;
      if (action == "g2048.up") direction = 2;
      if (action == "g2048.down") direction = 3;
      if (direction < 0) return false;
      int gained = 0;
      if (Move2048(&board, direction, &gained)) {
        score += gained;
        Spawn2048(&board);
        if (std::find(board.begin(), board.end(), 2048) != board.end()) won = true;
        if (!Has2048Move(board)) lost = true;
      }
    }
    SetIntArray(root, "board", board);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "score");
    cJSON_AddNumberToObject(root, "score", score);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "won");
    cJSON_AddBoolToObject(root, "won", won);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "lost");
    cJSON_AddBoolToObject(root, "lost", lost);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (widget->type == config::WidgetType::kMinesweeper) {
    Mines state = ReadMines(root);
    const size_t cells = static_cast<size_t>(state.width) * state.height;
    const auto reset = [&]() {
      state.mines.assign(cells, 0);
      state.revealed.assign(cells, 0);
      state.flags.assign(cells, 0);
      state.started = false;
      state.over = false;
      state.won = false;
      state.flag_mode = false;
    };
    if (action == "mine.new") {
      reset();
    } else if (action == "mine.mode") {
      state.flag_mode = !state.flag_mode;
    } else if (action.rfind("mine.cell:", 0) == 0 || action.rfind("mine.flag:",0)==0) {
      if (state.over) return false;
      const int comma = static_cast<int>(action.find(',', 10));
      if (comma < 0) return false;
      const int x = std::atoi(action.substr(10, static_cast<size_t>(comma) - 10).c_str());
      const int y = std::atoi(action.c_str() + comma + 1);
      if (x < 0 || y < 0 || x >= state.width || y >= state.height) return false;
      const size_t index = static_cast<size_t>(y) * state.width + x;
      if (state.revealed[index]) return false;
      if (state.flag_mode || action.rfind("mine.flag:",0)==0) {
        state.flags[index] = state.flags[index] ? 0 : 1;
      } else if (state.flags[index]) {
        return false;
      } else {
        if (!state.started) {
          // 首击安全：在点击格及周围 3x3 之外布雷。
          std::vector<int> candidates;
          for (int cy = 0; cy < state.height; ++cy) {
            for (int cx = 0; cx < state.width; ++cx) {
              if (std::abs(cx - x) <= 1 && std::abs(cy - y) <= 1) continue;
              candidates.push_back(cy * state.width + cx);
            }
          }
          std::shuffle(candidates.begin(), candidates.end(), Rng());
          for (int i = 0; i < state.count && i < static_cast<int>(candidates.size()); ++i) {
            state.mines[static_cast<size_t>(candidates[static_cast<size_t>(i)])] = 1;
          }
          state.started = true;
        }
        if (state.mines[index]) {
          state.revealed[index] = 1;
          state.over = true;
        } else {
          std::vector<size_t> stack{index};
          while (!stack.empty() && stack.size() < cells + 1) {
            const size_t current = stack.back();
            stack.pop_back();
            if (state.revealed[current] || state.flags[current]) continue;
            state.revealed[current] = 1;
            const int cx = static_cast<int>(current % static_cast<size_t>(state.width));
            const int cy = static_cast<int>(current / static_cast<size_t>(state.width));
            if (NeighborMines(state, cx, cy) != 0) continue;
            for (int dy = -1; dy <= 1; ++dy) {
              for (int dx = -1; dx <= 1; ++dx) {
                const int nx = cx + dx;
                const int ny = cy + dy;
                if (nx < 0 || ny < 0 || nx >= state.width || ny >= state.height) continue;
                const size_t neighbor = static_cast<size_t>(ny) * state.width + nx;
                if (!state.revealed[neighbor] && !state.mines[neighbor]) stack.push_back(neighbor);
              }
            }
          }
        }
        int revealed_count = 0;
        int flagged = 0;
        for (size_t i = 0; i < cells; ++i) {
          if (state.revealed[i]) ++revealed_count;
          if (state.flags[i]) ++flagged;
        }
        if (!state.over && revealed_count >= static_cast<int>(cells) - state.count) {
          state.over = true;
          state.won = true;
          for (size_t i = 0; i < cells; ++i) {
            if (state.mines[i] && !state.flags[i]) state.flags[i] = 1;
          }
        }
        (void)flagged;
      }
    } else {
      return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(root, "width");
    cJSON_AddNumberToObject(root, "width", state.width);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "height");
    cJSON_AddNumberToObject(root, "height", state.height);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "mine_count");
    cJSON_AddNumberToObject(root, "mine_count", state.count);
    SetIntArray(root, "mines", state.mines);
    SetIntArray(root, "revealed", state.revealed);
    SetIntArray(root, "flags", state.flags);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "started");
    cJSON_AddBoolToObject(root, "started", state.started);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "over");
    cJSON_AddBoolToObject(root, "over", state.over);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "won");
    cJSON_AddBoolToObject(root, "won", state.won);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "flag_mode");
    cJSON_AddBoolToObject(root, "flag_mode", state.flag_mode);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  if (widget->type == config::WidgetType::kTicTacToe) {
    std::vector<int> board = IntArray(root, "board", 9);
    int turn = GetInt(root, "turn", 1);
    const bool vs_ai = GetBool(root, "vs_ai", true);
    if (action == "ttt.new") {
      board.assign(9, 0);
      turn = 1;
    } else if (action.rfind("ttt.cell:", 0) == 0) {
      const int cell = std::clamp(std::atoi(action.c_str() + 9), 0, 8);
      if (board[static_cast<size_t>(cell)] != 0 || TicWinner(board) != 0) return false;
      if (vs_ai && turn == 2) return false;
      board[static_cast<size_t>(cell)] = turn;
      if (TicWinner(board) == 0) {
        turn = turn == 1 ? 2 : 1;
        if (vs_ai && turn == 2) {
          const int move = TicAiMove(board, 2);
          if (move >= 0) board[static_cast<size_t>(move)] = 2;
          if (TicWinner(board) == 0) turn = 1;
        }
      }
    } else {
      return false;
    }
    SetIntArray(root, "board", board);
    cJSON_DeleteItemFromObjectCaseSensitive(root, "turn");
    cJSON_AddNumberToObject(root, "turn", turn);
    widget->settings_json = json::PrintUnformatted(root);
    return true;
  }
  return false;
}

}  // namespace dw::widget
