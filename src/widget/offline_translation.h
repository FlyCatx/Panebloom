#pragma once
#include <cctype>
#include <string>
#include <string_view>

namespace dw::widget {
// Offline, bounded longest-phrase matching. Unknown words never trigger a
// remote request.
inline std::string OfflineTranslation(std::string input, bool lookup) {
  struct Term {
    std::string_view en, zh;
  };
  static constexpr Term words[]{{"good morning", "早上好"},
                                {"good evening", "晚上好"},
                                {"good night", "晚安"},
                                {"how are you", "你好吗"},
                                {"thank you", "谢谢你"},
                                {"thanks", "谢谢"},
                                {"you're welcome", "不客气"},
                                {"see you", "再见"},
                                {"goodbye", "再见"},
                                {"hello", "你好"},
                                {"world", "世界"},
                                {"nice to meet you", "很高兴认识你"},
                                {"welcome", "欢迎"},
                                {"how much", "多少钱"},
                                {"what time is it", "现在几点"},
                                {"what is your name", "你叫什么名字"},
                                {"my name is", "我的名字是"},
                                {"i am", "我是"},
                                {"you are", "你是"},
                                {"this is", "这是"},
                                {"that is", "那是"},
                                {"there is", "有"},
                                {"where is", "在哪里"},
                                {"the weather", "天气"},
                                {"very", "非常"},
                                {"good", "好"},
                                {"bad", "坏"},
                                {"love", "爱"},
                                {"like", "喜欢"},
                                {"want", "想要"},
                                {"need", "需要"},
                                {"have", "有"},
                                {"go to", "去"},
                                {"go", "去"},
                                {"read", "读"},
                                {"write", "写"},
                                {"study", "学习"},
                                {"learn", "学习"},
                                {"work", "工作"},
                                {"eat", "吃"},
                                {"drink", "喝"},
                                {"play", "玩"},
                                {"speak", "说"},
                                {"listen", "听"},
                                {"see", "看见"},
                                {"understand", "理解"},
                                {"know", "知道"},
                                {"i", "我"},
                                {"you", "你"},
                                {"she", "她"},
                                {"he", "他"},
                                {"we", "我们"},
                                {"they", "他们"},
                                {"it", "它"},
                                {"my", "我的"},
                                {"your", "你的"},
                                {"our", "我们的"},
                                {"this", "这"},
                                {"that", "那"},
                                {"is", "是"},
                                {"are", "是"},
                                {"a", "一个"},
                                {"an", "一个"},
                                {"one", "一"},
                                {"two", "二"},
                                {"three", "三"},
                                {"yes", "是的"},
                                {"no", "不"},
                                {"please", "请"},
                                {"and", "和"},
                                {"or", "或者"},
                                {"but", "但是"},
                                {"sorry", "对不起"},
                                {"help", "帮助"},
                                {"harbor", "港口"},
                                {"lake", "湖"},
                                {"river", "河流"},
                                {"sea", "海洋"},
                                {"mountain", "山"},
                                {"sky", "天空"},
                                {"sun", "太阳"},
                                {"moon", "月亮"},
                                {"star", "星星"},
                                {"rain", "雨"},
                                {"snow", "雪"},
                                {"wind", "风"},
                                {"flower", "花"},
                                {"tree", "树"},
                                {"spring", "春天"},
                                {"summer", "夏天"},
                                {"autumn", "秋天"},
                                {"winter", "冬天"},
                                {"beautiful", "美丽"},
                                {"happy", "开心"},
                                {"new", "新的"},
                                {"old", "旧的"},
                                {"big", "大的"},
                                {"small", "小的"},
                                {"red", "红色"},
                                {"blue", "蓝色"},
                                {"green", "绿色"},
                                {"today", "今天"},
                                {"tomorrow", "明天"},
                                {"yesterday", "昨天"},
                                {"morning", "早上"},
                                {"night", "夜晚"},
                                {"time", "时间"},
                                {"school", "学校"},
                                {"university", "大学"},
                                {"student", "学生"},
                                {"teacher", "老师"},
                                {"classroom", "教室"},
                                {"course", "课程"},
                                {"class", "班级"},
                                {"book", "书"},
                                {"books", "书籍"},
                                {"homework", "作业"},
                                {"exam", "考试"},
                                {"mathematics", "数学"},
                                {"math", "数学"},
                                {"english", "英语"},
                                {"chinese", "中文"},
                                {"history", "历史"},
                                {"data structure", "数据结构"},
                                {"computer", "电脑"},
                                {"science", "科学"},
                                {"language", "语言"},
                                {"friend", "朋友"},
                                {"family", "家庭"},
                                {"home", "家"},
                                {"city", "城市"},
                                {"china", "中国"},
                                {"music", "音乐"},
                                {"movie", "电影"},
                                {"water", "水"},
                                {"coffee", "咖啡"},
                                {"tea", "茶"},
                                {"milk", "牛奶"},
                                {"apple", "苹果"},
                                {"apples", "苹果"},
                                {"bread", "面包"},
                                {"rice", "米饭"},
                                {"food", "食物"},
                                {"cat", "猫"},
                                {"dog", "狗"},
                                {"bird", "鸟"},
                                {"calendar", "日历"},
                                {"timetable", "课程表"},
                                {"translation", "翻译"},
                                {"dictionary", "词典"},
                                {"desktop", "桌面"},
                                {"screen", "屏幕"},
                                {"widget", "组件"},
                                {"wallpaper", "壁纸"},
                                {"settings", "设置"},
                                {"file", "文件"},
                                {"test", "测试"},
                                {"software", "软件"},
                                {"programming", "编程"},
                                {"data", "数据"},
                                {"network", "网络"},
                                {"map", "地图"},
                                {"weather", "天气"},
                                {"light", "光"},
                                {"dark", "黑暗"},
                                {"breeze", "微风"},
                                {"wander", "漫步"},
                                {"glow", "发光"},
                                {"luxury", "奢侈"},
                                {"!", "！"},
                                {"?", "？"},
                                {".", "。"},
                                {",", "，"}};
  bool zh = false;
  for (char& ch : input) {
    if (static_cast<unsigned char>(ch) >= 0xe4) zh = true;
    if (ch >= 'A' && ch <= 'Z') ch = char(ch + 32);
  }
  std::string out;
  for (size_t pos = 0; pos < input.size();) {
    if (isspace(static_cast<unsigned char>(input[pos]))) {
      ++pos;
      continue;
    }
    std::string_view result;
    size_t n = 0;
    for (auto word : words) {
      auto key = zh ? word.zh : word.en;
      if (key.size() <= n || input.compare(pos, key.size(), key) != 0) continue;
      size_t end = pos + key.size();
      if (!zh && end < input.size() &&
          isalpha(static_cast<unsigned char>(input[end])))
        continue;
      n = key.size();
      result = zh ? word.en : word.zh;
    }
    if (!n || (lookup && n != input.size()))
      return lookup ? "本地词典未收录" : "本地短语库未覆盖该句";
    if (zh && !out.empty() &&
        !ispunct(static_cast<unsigned char>(result.front())))
      out += ' ';
    out += result;
    pos += n;
  }
  return out;
}
}  // namespace dw::widget
