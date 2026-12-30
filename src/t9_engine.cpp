#include "t9_engine.h"
#include <shlobj.h>
#include <stdio.h>
#include <string.h>
#include <cwctype>

namespace ds {

namespace {

bool IsWordChar(wchar_t c) {
    if (iswalpha(c) || c == L'\u0451' || c == L'\u0401' || c == L'-') return true;
    return false;
}

bool IsLatin(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

bool IsCyrillic(wchar_t c) {
    return (c >= 0x0410 && c <= 0x044F) || c == 0x0401 || c == 0x0451;
}

wchar_t LowerChar(wchar_t c) {
    if (c == L'\u0401') return L'\u0451';
    if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c + 32);
    if (c >= 0x0410 && c <= 0x042F) return static_cast<wchar_t>(c + 32);
    return static_cast<wchar_t>(towlower(c));
}

wchar_t UpperChar(wchar_t c) {
    if (c == L'\u0451') return L'\u0401';
    if (c >= L'a' && c <= L'z') return static_cast<wchar_t>(c - 32);
    if (c >= 0x0430 && c <= 0x044F) return static_cast<wchar_t>(c - 32);
    return static_cast<wchar_t>(towupper(c));
}

void ToLowerStr(const wchar_t* src, wchar_t* dst, int cap) {
    int i = 0;
    while (src[i] && i + 1 < cap) {
        dst[i] = LowerChar(src[i]);
        ++i;
    }
    dst[i] = 0;
}

// Detects accidental inverted CapsLock (e.g. "пРИВЕТ" -> true, "hELLO" -> true)
bool IsInvertedCaps(const wchar_t* s) {
    if (!s || !s[0]) return false;
    int alphaCount = 0;
    bool firstLower = false;
    bool restAllUpper = true;
    for (int i = 0; s[i]; ++i) {
        if (!iswalpha(s[i])) continue;
        ++alphaCount;
        bool isLow = (s[i] == LowerChar(s[i]));
        if (alphaCount == 1) {
            firstLower = isLow;
            if (!firstLower) return false;
        } else {
            if (isLow) {
                restAllUpper = false;
                break;
            }
        }
    }
    return firstLower && restAllUpper && alphaCount >= 3;
}

void ApplyCasePattern(const wchar_t* orig, wchar_t* target) {
    if (!orig[0] || !target[0]) return;
    if (IsInvertedCaps(orig)) {
        target[0] = UpperChar(target[0]);
        for (int i = 1; target[i]; ++i) target[i] = LowerChar(target[i]);
        return;
    }
    bool allUpper = true;
    int alphaCount = 0;
    for (int i = 0; orig[i]; ++i) {
        if (iswalpha(orig[i])) {
            ++alphaCount;
            if (orig[i] == LowerChar(orig[i])) allUpper = false;
        }
    }
    if (allUpper && alphaCount >= 2) {
        for (int i = 0; target[i]; ++i) target[i] = UpperChar(target[i]);
    } else if (orig[0] != LowerChar(orig[0])) {
        target[0] = UpperChar(target[0]);
    }
}

struct TypoEntry {
    const wchar_t* bad;
    const wchar_t* good;
};

const TypoEntry kTypos[] = {
    // Russian classic spelling & жи/ши, ча/ща, чу/щу
    { L"жызнь",     L"жизнь" },
    { L"жыр",       L"жир" },
    { L"жыть",      L"жить" },
    { L"машына",    L"машина" },
    { L"ошыбка",    L"ошибка" },
    { L"шырокий",   L"широкий" },
    { L"большый",   L"большой" },
    { L"хорошый",   L"хороший" },
    { L"чяй",       L"чай" },
    { L"чяс",       L"час" },
    { L"чясто",     L"часто" },
    { L"щяс",       L"сейчас" },
    { L"щас",       L"сейчас" },
    { L"щястье",    L"счастье" },
    { L"чюдо",      L"чудо" },
    { L"чювство",   L"чувство" },
    { L"чють",      L"чуть" },
    { L"ищю",       L"ищу" },
    { L"хочю",      L"хочу" },
    // Russian everyday typos
    { L"превет",    L"привет" },
    { L"прив",      L"привет" },
    { L"прівет",    L"привет" },
    { L"севодня",   L"сегодня" },
    { L"сегдня",    L"сегодня" },
    { L"сгодя",     L"сегодня" },
    { L"извени",    L"извини" },
    { L"извените",  L"извините" },
    { L"здрасте",   L"здравствуйте" },
    { L"здраствуй", L"здравствуй" },
    { L"зделать",   L"сделать" },
    { L"зделай",    L"сделай" },
    { L"зделал",    L"сделал" },
    { L"зделаем",   L"сделаем" },
    { L"пожалуста", L"пожалуйста" },
    { L"пожалуйсто",L"пожалуйста" },
    { L"девченка",  L"девчонка" },
    { L"кароче",    L"короче" },
    { L"канешно",   L"конечно" },
    { L"канеш",     L"конечно" },
    { L"ваще",      L"вообще" },
    { L"вобще",     L"вообще" },
    { L"наверно",   L"наверное" },
    { L"програма",  L"программа" },
    { L"приложенние",L"приложение" },
    { L"интернет",  L"интернет" },
    { L"какойто",   L"какой-то" },
    { L"какаято",   L"какая-то" },
    { L"какоето",   L"какое-то" },
    { L"ктото",     L"кто-то" },
    { L"чтото",     L"что-то" },
    { L"гдето",     L"где-то" },
    { L"както",     L"как-то" },
    { L"почемуто",  L"почему-то" },
    { L"когдато",   L"когда-то" },
    { L"кудато",    L"куда-то" },
    { L"откудато",  L"откуда-то" },
    { L"потомучто", L"потому что" },
    { L"впринципе", L"в принципе" },
    { L"вообщем",   L"в общем" },
    { L"всетаки",   L"всё-таки" },
    { L"всётаки",   L"всё-таки" },
    { L"какбудто",  L"как будто" },
    { L"незнаю",    L"не знаю" },
    { L"втечение",  L"в течение" },
    { L"втечении",  L"в течение" },
    { L"изза",      L"из-за" },
    { L"изпод",     L"из-под" },
    { L"вопервых",  L"во-первых" },
    { L"вовторых",  L"во-вторых" },
    { L"втретьих",  L"в-третьих" },
    { L"помоему",   L"по-моему" },
    { L"потвоему",  L"по-твоему" },
    { L"понашему",  L"по-нашему" },
    { L"полюбому",  L"по-любому" },
    { L"походу",    L"по ходу" },
    { L"всёравно",  L"всё равно" },
    { L"всеравно",  L"всё равно" },
    { L"кактотак",  L"как-то так" },
    { L"доброеутро",L"доброе утро" },
    { L"немогу",    L"не могу" },
    { L"нехочу",    L"не хочу" },
    { L"небуду",    L"не буду" },
    { L"незнал",    L"не знал" },
    { L"помойму",   L"по-моему" },
    { L"сичас",     L"сейчас" },
    { L"щастливо",  L"счастливо" },
    { L"паралельно",L"параллельно" },
    { L"коментарий",L"комментарий" },
    { L"экспириенс",L"опыт" },
    { L"вобщем",    L"в общем" },
    { L"какдела",   L"как дела" },
    { L"спокойнойночи", L"спокойной ночи" },
    { L"dont",      L"don't" },
    { L"cant",      L"can't" },
    { L"wont",      L"won't" },
    { L"didnt",     L"didn't" },
    { L"doesnt",    L"doesn't" },
    { L"isnt",      L"isn't" },
    { L"arent",     L"aren't" },
    { L"wasnt",     L"wasn't" },
    { L"werent",    L"weren't" },
    { L"havent",    L"haven't" },
    { L"hasnt",     L"hasn't" },
    { L"wouldnt",   L"wouldn't" },
    { L"couldnt",   L"couldn't" },
    { L"shouldnt",  L"shouldn't" },
    { L"thats",     L"that's" },
    { L"whats",     L"what's" },
    { L"youre",     L"you're" },
    { L"theyre",    L"they're" },
    { L"weve",      L"we've" },
    { L"ive",       L"I've" },
    { L"im",        L"I'm" },
    { L"ill",       L"I'll" },
    { L"idk",       L"I don't know" },
    { L"tbh",       L"to be honest" },
    { L"btw",       L"by the way" },
    { L"brb",       L"be right back" },
    { L"omw",       L"on my way" },
    { L"imo",       L"in my opinion" },
    { L"fyi",       L"for your info" },
    { L"np",        L"no problem" },
    { L"ty",        L"thank you" },
    { L"gm",        L"good morning" },
    { L"gn",        L"good night" },
    { L"sry",       L"sorry" },
    { L"rn",        L"right now" },
    { L"tho",       L"though" },
    { L"gonna",     L"going to" },
    { L"wanna",     L"want to" },
    { L"gotta",     L"got to" },
    { L"поэтому",   L"поэтому" },
    { L"прийду",    L"приду" },
    { L"будущий",   L"будущий" },
    { L"будущее",   L"будущее" },
    { L"сильно",    L"сильно" },
    { L"скучаю",    L"скучаю" },
    { L"учоба",     L"учёба" },
    { L"купит",     L"купить" },
    { L"завтр",     L"завтра" },
    { L"хорош",     L"хорошо" },
    { L"тысяч",     L"тысяча" },
    // Russian popular chat shorthand
    { L"спс",       L"спасибо" },
    { L"пж",        L"пожалуйста" },
    { L"пжл",       L"пожалуйста" },
    { L"норм",      L"нормально" },
    { L"кст",       L"кстати" },
    { L"крч",       L"короче" },
    { L"ток",       L"только" },
    { L"чтоб",      L"чтобы" },
    { L"мб",        L"может быть" },
    { L"др",        L"день рождения" },
    { L"нз",        L"не за что" },
    { L"тд",        L"т.д." },
    { L"тп",        L"т.п." },
    { L"хз",        L"не знаю" },
    { L"сек",       L"секунду" },
    { L"мин",       L"минут" },
    { L"оч",        L"очень" },
    { L"че",        L"что" },
    { L"чё",        L"что" },
    { L"ща",        L"сейчас" },
    { L"поч",       L"почему" },
    { L"скок",      L"сколько" },
    // English everyday typos & shorthand
    { L"teh",       L"the" },
    { L"adn",       L"and" },
    { L"taht",      L"that" },
    { L"wiht",      L"with" },
    { L"becuase",   L"because" },
    { L"beacuse",   L"because" },
    { L"recieve",   L"receive" },
    { L"definately",L"definitely" },
    { L"definetly", L"definitely" },
    { L"seperate",  L"separate" },
    { L"thx",       L"thanks" },
    { L"tnx",       L"thanks" },
    { L"pls",       L"please" },
    { L"plz",       L"please" },
    { L"msg",       L"message" },
    { L"toda",      L"today" },
    { L"tommorow",  L"tomorrow" },
    { L"tomorow",   L"tomorrow" },
    { L"untill",    L"until" },
    { L"wich",      L"which" },
    { L"wont",      L"won't" },
    { L"dont",      L"don't" },
    { L"cant",      L"can't" },
    { L"didnt",     L"didn't" },
    { L"doesnt",    L"doesn't" },
    { L"isnt",      L"isn't" },
    { L"arent",     L"aren't" },
    { L"wasnt",     L"wasn't" },
    { L"werent",    L"weren't" },
    { L"shouldnt",  L"shouldn't" },
    { L"wouldnt",   L"wouldn't" },
    { L"couldnt",   L"couldn't" },
    { L"im",        L"I'm" },
    { L"ive",       L"I've" },
    { L"ill",       L"I'll" },
    { L"helo",      L"hello" },
    { L"wrld",      L"world" },
    { L"rn",        L"right now" },
    { L"idk",       L"I don't know" },
    { L"imo",       L"in my opinion" },
    { L"tbh",       L"to be honest" },
    { L"btw",       L"by the way" },
    { L"gonna",     L"going to" },
    { L"wanna",     L"want to" },
    { L"kinda",     L"kind of" },
    { L"occured",   L"occurred" },
    { L"adress",    L"address" },
    { L"bussiness", L"business" },
    { L"calender",  L"calendar" },
    { L"existance", L"existence" },
    { L"goverment", L"government" },
    { L"happend",   L"happened" },
    { L"knowlege",  L"knowledge" },
    { L"necesary",  L"necessary" },
    { L"wierd",     L"weird" },
    { L"realy",     L"really" },
    { L"freind",    L"friend" },
    { L"thier",     L"their" }
};

// High-frequency Russian & English dictionary (~580 words, zero heap, instant lookup)
const wchar_t* const kDict[] = {
    // --- RU: Greetings, etiquette, feelings ---
    L"привет", L"приветствие", L"здравствуйте", L"здравствуй", L"добрый", L"доброе", L"добрая", L"добрые",
    L"день", L"утро", L"вечер", L"ночь", L"пока", L"прощай", L"спасибо", L"благодарю", L"пожалуйста",
    L"извини", L"извините", L"прости", L"простите", L"хорошо", L"отлично", L"прекрасно", L"замечательно",
    L"нормально", L"классно", L"круто", L"супер", L"здорово", L"приятно", L"понятно", L"ясно", L"конечно",
    L"наверное", L"кажется", L"возможно", L"кстати", L"короче", L"вообще", L"честно", L"впрочем", L"пожалуй",
    L"значит", L"например", L"однако", L"надеюсь", L"правда", L"серьёзно", L"точно", L"действительно",
    L"ладно", L"давай", L"давайте", L"слушай", L"смотри", L"знаешь", L"понимаешь", L"видимо", L"похоже",
    L"радость", L"счастье", L"грустно", L"весело", L"интересно", L"скучно", L"смешно", L"странно", L"важно",
    L"срочно", L"опасно", L"спокойно", L"устал", L"устала", L"доволен", L"готов", L"готова", L"согласен",
    // --- RU: Time, calendar, weather, seasons ---
    L"сегодня", L"завтра", L"послезавтра", L"вчера", L"позавчера", L"сейчас", L"теперь", L"потом", L"позже",
    L"раньше", L"скоро", L"недавно", L"давно", L"всегда", L"никогда", L"часто", L"редко", L"иногда", L"обычно",
    L"время", L"таймер", L"секундомер", L"минута", L"минуты", L"минут", L"секунда", L"секунды", L"секунду",
    L"час", L"часа", L"часов", L"сутки", L"неделя", L"недели", L"месяц", L"год", L"года", L"лет",
    L"понедельник", L"вторник", L"среда", L"четверг", L"пятница", L"суббота", L"воскресенье", L"выходные",
    L"январь", L"февраль", L"март", L"апрель", L"май", L"июнь", L"июль", L"август", L"сентябрь", L"октябрь",
    L"ноябрь", L"декабрь", L"праздник", L"рождение", L"погода", L"прогноз", L"снег", L"дождь", L"ливень",
    L"ветер", L"гроза", L"туман", L"солнце", L"солнечно", L"облачно", L"пасмурно", L"тепло", L"жарко",
    L"холодно", L"мороз", L"прохладно", L"зима", L"весна", L"лето", L"осень", L"температура", L"градусов",
    // --- RU: Pronouns, conjunctions, particles, adverbs ---
    L"я", L"ты", L"он", L"она", L"оно", L"мы", L"вы", L"они", L"меня", L"тебя", L"его", L"её", L"нас", L"вас", L"их",
    L"мне", L"тебе", L"ему", L"ей", L"нам", L"вам", L"им", L"мой", L"твой", L"наш", L"ваш", L"свой",
    L"себя", L"себе", L"собой", L"это", L"этого", L"этому", L"этим", L"этом", L"этот", L"эта", L"эти",
    L"нужно", L"надо", L"можно", L"нельзя", L"стоит", L"хватит", L"есть", L"нет", L"был", L"была", L"было", L"были",
    L"очень", L"сильно", L"слегка", L"чуть", L"почти", L"совсем", L"просто", L"только", L"тоже", L"также",
    L"даже", L"уже", L"ещё", L"лишь", L"ведь", L"разве", L"неужели", L"чтобы", L"потому", L"поскольку",
    L"когда", L"почему", L"зачем", L"откуда", L"куда", L"где", L"как", L"кто", L"что", L"какой", L"какая",
    L"какое", L"какие", L"который", L"которая", L"которое", L"которые", L"чей", L"сколько", L"если", L"хотя",
    L"будто", L"словно", L"причём", L"притом", L"поэтому", L"зато", L"здесь", L"тут", L"там", L"везде",
    L"нигде", L"рядом", L"далеко", L"близко", L"дома", L"вместе", L"отдельно", L"быстро", L"медленно",
    L"легко", L"сложно", L"трудно", L"красиво", L"удобно", L"полезно", L"правильно", L"неправильно",
    L"лучше", L"хуже", L"больше", L"меньше", L"дальше", L"раньше", L"позже", L"снова", L"опять", L"назад",
    L"вперёд", L"вверх", L"вниз", L"справа", L"слева", L"прямо", L"между", L"через", L"после", L"перед",
    // --- RU: Everyday verbs ---
    L"хочу", L"хочешь", L"хочет", L"хотим", L"хотят", L"могу", L"можешь", L"может", L"можем", L"могут",
    L"буду", L"будешь", L"будет", L"будем", L"будут", L"знаю", L"знаешь", L"знает", L"думаю", L"думаешь",
    L"считаю", L"вижу", L"видишь", L"слышу", L"слышишь", L"люблю", L"нравится", L"скучаю", L"жду", L"ждём",
    L"иду", L"идёшь", L"идёт", L"идём", L"еду", L"едешь", L"делаю", L"делаешь", L"делает", L"делаем",
    L"сделать", L"сделай", L"сделал", L"сделала", L"сделаем", L"делать", L"быть", L"стать", L"жить", L"жизнь",
    L"работать", L"учиться", L"играть", L"смотреть", L"слушать", L"читать", L"писать", L"написать",
    L"сказать", L"говорить", L"спросить", L"ответить", L"рассказать", L"поговорить", L"позвонить", L"отправить",
    L"получить", L"купить", L"продать", L"взять", L"дать", L"отдать", L"найти", L"искать", L"открыть",
    L"закрыть", L"начать", L"закончить", L"продолжить", L"помочь", L"помогать", L"попробовать", L"проверить",
    L"исправить", L"настроить", L"установить", L"удалить", L"скачать", L"загрузить", L"сохранить", L"включить",
    L"выключить", L"запустить", L"остановить", L"выбрать", L"добавить", L"убрать", L"изменить", L"создать",
    L"помнить", L"напомнить", L"забыть", L"успеть", L"успею", L"пойти", L"прийти", L"приду", L"выйти",
    L"зайти", L"вернуться", L"уехать", L"приехать", L"встретиться", L"погулять", L"отдохнуть", L"спать",
    L"проснуться", L"встать", L"есть", L"поесть", L"выпить", L"готовить", L"заказать", L"оплатить",
    L"забрать", L"передать", L"показать", L"объяснить", L"понять", L"решить", L"подумать", L"поверить",
    // --- RU: Nouns (life, study, shopping, food, people, places) ---
    L"дом", L"квартира", L"комната", L"кухня", L"улица", L"город", L"страна", L"дорога", L"поездка", L"путь",
    L"работа", L"офис", L"проект", L"задача", L"задачи", L"задание", L"дело", L"дела", L"встреча", L"созвон",
    L"учеба", L"учёба", L"школа", L"университет", L"колледж", L"пары", L"урок", L"экзамен", L"зачёт", L"тетрадь",
    L"книга", L"статья", L"заметка", L"заметки", L"список", L"план", L"планы", L"идея", L"идеи", L"цель",
    L"покупки", L"магазин", L"маркет", L"аптека", L"кафе", L"ресторан", L"банк", L"почта", L"доставка", L"заказ",
    L"товар", L"цена", L"скидка", L"деньги", L"карта", L"оплата", L"чек", L"счёт", L"бюджет", L"зарплата",
    L"еда", L"завтрак", L"обед", L"ужин", L"перекус", L"хлеб", L"молоко", L"сыр", L"масло", L"яйца",
    L"мясо", L"курица", L"рыба", L"овощи", L"фрукты", L"яблоки", L"бананы", L"картошка", L"макароны", L"рис",
    L"суп", L"салат", L"пицца", L"суши", L"бургер", L"шоколад", L"торт", L"сахар", L"соль", L"кофе", L"чай", L"вода", L"сок",
    L"друг", L"подруга", L"друзья", L"семья", L"мама", L"папа", L"брат", L"сестра", L"бабушка", L"дедушка",
    L"ребёнок", L"дети", L"человек", L"люди", L"парень", L"девушка", L"девчонка", L"коллега", L"учитель",
    L"тренировка", L"спорт", L"зал", L"бег", L"прогулка", L"отдых", L"отпуск", L"сон", L"здоровье", L"успех", L"удачи",
    L"проблема", L"ошибка", L"решение", L"вопрос", L"ответ", L"пример", L"смысл", L"причина", L"результат",
    L"адрес", L"телефон", L"номер", L"пароль", L"логин", L"почта", L"канал", L"группа", L"чат", L"сообщение",
    L"звонок", L"фото", L"картинка", L"история", L"новость", L"новости", L"машина", L"автобус", L"метро", L"такси", L"поезд", L"самолёт",
    // --- RU: Tech, gaming, media, DesktopSnow ---
    L"музыка", L"песня", L"трек", L"альбом", L"звук", L"громкость", L"пауза", L"плейлист", L"видео", L"ролик",
    L"фильм", L"сериал", L"аниме", L"стрим", L"игра", L"игры", L"катка", L"матч", L"сервер", L"пинг",
    L"компьютер", L"ноутбук", L"монитор", L"экран", L"окно", L"вкладка", L"браузер", L"сайт", L"страница",
    L"папка", L"файл", L"файлы", L"ссылка", L"текст", L"шрифт", L"код", L"скрипт", L"программа", L"приложение",
    L"установка", L"установщик", L"обновление", L"версия", L"настройка", L"настройки", L"система", L"процессор",
    L"видеокарта", L"память", L"диск", L"нагрузка", L"заряд", L"батарея", L"наушники", L"колонки", L"микрофон",
    L"мышь", L"мышка", L"клавиатура", L"геймпад", L"устройство", L"подключено", L"остров", L"стиль", L"тема",
    L"сезон", L"сакура", L"снежинка", L"снеговик", L"персонаж", L"чиби", L"кристалл", L"облако", L"минимал",
    // --- RU: Adjectives ---
    L"новый", L"новая", L"новое", L"старый", L"большой", L"большая", L"маленький", L"хороший", L"плохой",
    L"красивый", L"крутой", L"удобный", L"быстрый", L"лёгкий", L"сложный", L"важный", L"нужный", L"главный",
    L"следующий", L"последний", L"первый", L"второй", L"третий", L"другой", L"такой", L"каждый", L"целый",
    L"весь", L"вся", L"всё", L"все", L"сам", L"сама", L"свободный", L"занят", L"горячий", L"холодный",
    L"вкусный", L"свежий", L"белый", L"чёрный", L"красный", L"синий", L"зелёный", L"жёлтый", L"широкий",
    // --- RU: Major cities ---
    L"москва", L"санкт-петербург", L"питер", L"минск", L"алматы", L"астана", L"киев", L"казань",
    L"новосибирск", L"екатеринбург", L"самара", L"сочи", L"краснодар", L"нижний", L"ростов", L"воронеж",
    L"уфа", L"пермь", L"омск", L"челябинск", L"владивосток", L"калининград", L"тюмень", L"саратов",
    L"волгоград", L"иркутск", L"томск", L"барнаул", L"ярославль", L"тула", L"рязань",
    // --- EN: Common words, tech, apps, cities ---
    L"hello", L"world", L"thanks", L"thank", L"please", L"sorry", L"today", L"tomorrow", L"yesterday", L"morning",
    L"evening", L"night", L"music", L"song", L"track", L"player", L"volume", L"weather", L"winter", L"spring",
    L"summer", L"autumn", L"notes", L"note", L"todo", L"list", L"task", L"tasks", L"work", L"project", L"idea",
    L"ideas", L"plan", L"check", L"update", L"build", L"test", L"debug", L"error", L"fixed", L"ready", L"done",
    L"start", L"stop", L"open", L"close", L"save", L"copy", L"paste", L"delete", L"search", L"create", L"change",
    L"settings", L"system", L"battery", L"device", L"mouse", L"keyboard", L"headphones", L"gamepad", L"screen",
    L"desktop", L"snow", L"island", L"theme", L"glass", L"style", L"video", L"photo", L"image", L"file", L"folder",
    L"link", L"code", L"script", L"windows", L"google", L"chrome", L"discord", L"steam", L"spotify", L"telegram",
    L"youtube", L"github", L"reddit", L"twitch", L"claude", L"gemini", L"chatgpt", L"because", L"between",
    L"different", L"important", L"message", L"meeting", L"monday", L"tuesday", L"wednesday", L"thursday",
    L"friday", L"saturday", L"sunday", L"weekend", L"coffee", L"water", L"shopping", L"reminder", L"password",
    L"address", L"number", L"email", L"friend", L"family", L"always", L"never", L"maybe", L"about", L"before",
    L"after", L"should", L"would", L"could", L"without", L"with", L"from", L"that", L"this", L"they", L"them",
    L"there", L"their", L"which", L"where", L"when", L"what", L"really", L"actually", L"however", L"probably",
    L"definitely", L"separate", L"receive", L"believe", L"achieve", L"thought", L"through", L"enough", L"little",
    L"around", L"follow", L"happened", L"awesome", L"amazing", L"perfect", L"better", L"faster", L"simple",
    L"moscow", L"london", L"berlin", L"paris", L"tokyo", L"seoul", L"dubai", L"madrid", L"rome", L"chicago"
};

int DamerauDist(const wchar_t* a, int la, const wchar_t* b, int lb) {
    if (la > 24 || lb > 24) return 99;
    int dp[26][26] = {};
    for (int i = 0; i <= la; ++i) dp[i][0] = i;
    for (int j = 0; j <= lb; ++j) dp[0][j] = j;
    for (int i = 1; i <= la; ++i) {
        for (int j = 1; j <= lb; ++j) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int d = dp[i - 1][j] + 1;
            if (dp[i][j - 1] + 1 < d) d = dp[i][j - 1] + 1;
            if (dp[i - 1][j - 1] + cost < d) d = dp[i - 1][j - 1] + cost;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                if (dp[i - 2][j - 2] + 1 < d) d = dp[i - 2][j - 2] + 1;
            }
            dp[i][j] = d;
        }
    }
    return dp[la][lb];
}

// Standard QWERTY <-> ЙЦУКЕН mapping
static const wchar_t* kEnMap = L"qwertyuiop[]asdfghjkl;'zxcvbnm,.`";
static const wchar_t* kRuMap = L"\u0439\u0446\u0443\u043a\u0435\u043d\u0433\u0448\u0449\u0437\u0445\u044a"
                               L"\u0444\u044b\u0432\u0430\u043f\u0440\u043e\u043b\u0434\u0436\u044d"
                               L"\u044f\u0447\u0441\u043c\u0438\u0442\u044c\u0431\u044e\u0451";

bool GetT9FilePath(wchar_t* out, DWORD cap) {
    wchar_t dir[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, dir) != S_OK || !dir[0]) return false;
    wchar_t sub[MAX_PATH] = {};
    swprintf_s(sub, L"%s\\DesktopSnow", dir);
    CreateDirectoryW(sub, nullptr);
    swprintf_s(out, cap, L"%s\\t9_words.txt", sub);
    return true;
}

bool ExactInDict(const wchar_t* low) {
    constexpr int kDictN = static_cast<int>(sizeof(kDict) / sizeof(kDict[0]));
    for (int i = 0; i < kDictN; ++i) {
        if (wcscmp(kDict[i], low) == 0) return true;
    }
    return false;
}

void PushUnique(T9Suggestions* out, const wchar_t* word, bool isLayout) {
    if (!out || !word || !word[0] || out->count >= 4) return;
    for (int i = 0; i < out->count; ++i) {
        if (_wcsicmp(out->items[i], word) == 0) return;
    }
    lstrcpynW(out->items[out->count], word, 40);
    out->isLayoutFix[out->count] = isLayout;
    out->count++;
}

} // namespace

bool T9Engine::ConvertLayoutEnToRu(const wchar_t* in, wchar_t* out, int cap) {
    if (!in || !out || cap <= 1) return false;
    int len = 0;
    bool changed = false;
    for (int i = 0; in[i] && len + 1 < cap; ++i) {
        wchar_t lc = LowerChar(in[i]);
        const wchar_t* p = wcschr(kEnMap, lc);
        if (p) {
            out[len++] = kRuMap[p - kEnMap];
            changed = true;
        } else {
            out[len++] = lc;
        }
    }
    out[len] = 0;
    return changed;
}

bool T9Engine::ConvertLayoutRuToEn(const wchar_t* in, wchar_t* out, int cap) {
    if (!in || !out || cap <= 1) return false;
    int len = 0;
    bool changed = false;
    for (int i = 0; in[i] && len + 1 < cap; ++i) {
        wchar_t lc = LowerChar(in[i]);
        const wchar_t* p = wcschr(kRuMap, lc);
        if (p) {
            out[len++] = kEnMap[p - kRuMap];
            changed = true;
        } else {
            out[len++] = lc;
        }
    }
    out[len] = 0;
    return changed;
}

int T9Engine::ExtractLastWordStart(const wchar_t* text, int len) {
    if (!text || len <= 0) return 0;
    int pos = len;
    while (pos > 0 && IsWordChar(text[pos - 1])) --pos;
    return pos;
}

void T9Engine::LoadUserWords() {
    m_userCount = 0;
    m_scCount = 0;
    wchar_t fp[MAX_PATH] = {};
    if (!GetT9FilePath(fp, MAX_PATH)) return;
    HANDLE h = CreateFileW(fp, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD fsz = GetFileSize(h, nullptr);
    if (fsz > 0 && fsz < 32768) {
        char buf[32768] = {};
        DWORD rd = 0;
        if (ReadFile(h, buf, fsz, &rd, nullptr) && rd > 0) {
            buf[rd] = 0;
            char* line = buf;
            while (line && *line) {
                char* nl = line;
                while (*nl && *nl != '\r' && *nl != '\n') ++nl;
                char saved = *nl;
                *nl = 0;
                if (*line) {
                    char* tab = strchr(line, '\t');
                    if (tab && m_scCount < kMaxShortcuts) {
                        *tab = 0;
                        wchar_t wa[24] = {}, we[64] = {};
                        MultiByteToWideChar(CP_UTF8, 0, line, -1, wa, 24);
                        MultiByteToWideChar(CP_UTF8, 0, tab + 1, -1, we, 64);
                        if (wa[0] && we[0]) {
                            ToLowerStr(wa, m_scAlias[m_scCount], 24);
                            lstrcpynW(m_scExp[m_scCount], we, 64);
                            ++m_scCount;
                        }
                    } else if (!tab && m_userCount < kMaxUserWords) {
                        wchar_t w[32] = {};
                        MultiByteToWideChar(CP_UTF8, 0, line, -1, w, 32);
                        if (lstrlenW(w) >= 3) {
                            ToLowerStr(w, m_userWords[m_userCount], 32);
                            m_userFreq[m_userCount] = 1;
                            ++m_userCount;
                        }
                    }
                }
                if (!saved) break;
                line = nl + 1;
                while (*line == '\r' || *line == '\n') ++line;
            }
        }
    }
    CloseHandle(h);
}

void T9Engine::SaveUserWords() const {
    wchar_t fp[MAX_PATH] = {};
    if (!GetT9FilePath(fp, MAX_PATH)) return;
    HANDLE h = CreateFileW(fp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < m_userCount; ++i) {
        char u8[128] = {};
        int n = WideCharToMultiByte(CP_UTF8, 0, m_userWords[i], -1, u8, sizeof(u8), nullptr, nullptr);
        if (n > 1) {
            u8[n - 1] = '\n';
            DWORD wr = 0;
            WriteFile(h, u8, static_cast<DWORD>(n), &wr, nullptr);
        }
    }
    for (int i = 0; i < m_scCount; ++i) {
        wchar_t lineW[100] = {};
        swprintf_s(lineW, L"%s\t%s", m_scAlias[i], m_scExp[i]);
        char u8[260] = {};
        int n = WideCharToMultiByte(CP_UTF8, 0, lineW, -1, u8, sizeof(u8), nullptr, nullptr);
        if (n > 1) {
            u8[n - 1] = '\n';
            DWORD wr = 0;
            WriteFile(h, u8, static_cast<DWORD>(n), &wr, nullptr);
        }
    }
    CloseHandle(h);
}

bool T9Engine::AddUserWord(const wchar_t* word) {
    if (!word) return false;
    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);
    if (lstrlenW(low) < 2) return false;
    for (int i = 0; i < m_userCount; ++i) {
        if (wcscmp(m_userWords[i], low) == 0) return false;
    }
    if (m_userCount >= kMaxUserWords) return false;
    lstrcpynW(m_userWords[m_userCount], low, 32);
    m_userFreq[m_userCount] = 5;
    ++m_userCount;
    SaveUserWords();
    return true;
}

bool T9Engine::RemoveUserWord(int idx) {
    if (idx < 0 || idx >= m_userCount) return false;
    for (int i = idx; i + 1 < m_userCount; ++i) {
        lstrcpynW(m_userWords[i], m_userWords[i + 1], 32);
        m_userFreq[i] = m_userFreq[i + 1];
    }
    --m_userCount;
    SaveUserWords();
    return true;
}

void T9Engine::ResetUserWords() {
    m_userCount = 0;
    m_scCount = 0;
    SaveUserWords();
}

bool T9Engine::SetShortcut(const wchar_t* alias, const wchar_t* expansion) {
    if (!alias || !expansion || !alias[0] || !expansion[0]) return false;
    wchar_t low[24] = {};
    ToLowerStr(alias, low, 24);
    for (int i = 0; i < m_scCount; ++i) {
        if (wcscmp(m_scAlias[i], low) == 0) {
            lstrcpynW(m_scExp[i], expansion, 64);
            SaveUserWords();
            return true;
        }
    }
    if (m_scCount >= kMaxShortcuts) return false;
    lstrcpynW(m_scAlias[m_scCount], low, 24);
    lstrcpynW(m_scExp[m_scCount], expansion, 64);
    ++m_scCount;
    SaveUserWords();
    return true;
}

bool T9Engine::RemoveShortcut(int idx) {
    if (idx < 0 || idx >= m_scCount) return false;
    for (int i = idx; i + 1 < m_scCount; ++i) {
        lstrcpynW(m_scAlias[i], m_scAlias[i + 1], 24);
        lstrcpynW(m_scExp[i], m_scExp[i + 1], 64);
    }
    --m_scCount;
    SaveUserWords();
    return true;
}

void T9Engine::LearnWord(const wchar_t* word) {
    if (!word) return;
    int len = lstrlenW(word);
    if (len < 3 || len >= 30) return;
    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);
    if (ExactInDict(low)) return;
    for (int i = 0; i < m_userCount; ++i) {
        if (wcscmp(m_userWords[i], low) == 0) {
            if (m_userFreq[i] < 60000) m_userFreq[i]++;
            return;
        }
    }
    if (m_userCount < kMaxUserWords) {
        lstrcpynW(m_userWords[m_userCount], low, 32);
        m_userFreq[m_userCount] = 1;
        ++m_userCount;
        SaveUserWords();
    }
}

void T9Engine::Suggest(const wchar_t* word, T9Suggestions* out) const {
    if (!out) return;
    *out = {};
    if (!word || !word[0]) return;

    int len = lstrlenW(word);
    if (len < 2 || len >= 30) return;
    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);

    // 0. User custom shortcuts (e.g. "почта" -> "example@mail.com")
    for (int i = 0; i < m_scCount; ++i) {
        if (wcscmp(m_scAlias[i], low) == 0) {
            PushUnique(out, m_scExp[i], false);
        }
    }

    // 0b. Inverted CapsLock suggestion (e.g. "пРИВЕТ" -> "Привет")
    if (IsInvertedCaps(word)) {
        wchar_t fixedCase[40] = {};
        lstrcpynW(fixedCase, low, 40);
        fixedCase[0] = UpperChar(fixedCase[0]);
        PushUnique(out, fixedCase, false);
    }

    // 0b. Collapse stretched repeated letters ("привееет" -> "привет", "хорошшо" -> "хорошо")
    if (len >= 4) {
        wchar_t squashed[32] = {};
        int sq = 0;
        for (int i = 0; low[i] && sq < 30; ++i) {
            if (sq >= 2 && low[i] == squashed[sq - 1] && low[i] == squashed[sq - 2]) continue;
            squashed[sq++] = low[i];
        }
        squashed[sq] = 0;
        if (sq < len && ExactInDict(squashed)) {
            wchar_t tmp[40] = {};
            lstrcpynW(tmp, squashed, 40);
            ApplyCasePattern(word, tmp);
            PushUnique(out, tmp, false);
        }
        // Also collapse double letters into single if double is not in dict ("приввет" -> "привет")
        if (!ExactInDict(low)) {
            wchar_t dedup[32] = {};
            int dq = 0;
            for (int i = 0; low[i] && dq < 30; ++i) {
                if (dq >= 1 && low[i] == dedup[dq - 1]) continue;
                dedup[dq++] = low[i];
            }
            dedup[dq] = 0;
            if (dq < len && ExactInDict(dedup)) {
                wchar_t tmp[40] = {};
                lstrcpynW(tmp, dedup, 40);
                ApplyCasePattern(word, tmp);
                PushUnique(out, tmp, false);
            }
        }
    }

    // 1. Check explicit common typo / shorthand / phrase table first
    constexpr int kTypoN = static_cast<int>(sizeof(kTypos) / sizeof(kTypos[0]));
    for (int i = 0; i < kTypoN; ++i) {
        if (wcscmp(kTypos[i].bad, low) == 0 && wcscmp(kTypos[i].good, low) != 0) {
            wchar_t tmp[40] = {};
            lstrcpynW(tmp, kTypos[i].good, 40);
            ApplyCasePattern(word, tmp);
            PushUnique(out, tmp, false);
        }
    }

    // 2. Check RU<->EN wrong keyboard layout (e.g. "ghbdtn" -> "привет", "vjcrdf" -> "москва")
    bool hasLat = false, hasCyr = false;
    for (int i = 0; low[i]; ++i) {
        if (IsLatin(low[i])) hasLat = true;
        if (IsCyrillic(low[i])) hasCyr = true;
    }
    if (hasLat && !hasCyr && len >= 3) {
        wchar_t ru[40] = {};
        if (ConvertLayoutEnToRu(low, ru, 40) && ExactInDict(ru)) {
            ApplyCasePattern(word, ru);
            PushUnique(out, ru, true);
        }
    } else if (hasCyr && !hasLat && len >= 3) {
        wchar_t en[40] = {};
        if (ConvertLayoutRuToEn(low, en, 40) && ExactInDict(en)) {
            ApplyCasePattern(word, en);
            PushUnique(out, en, true);
        }
    }

    // 3. Prefix completions from user words sorted by frequency descending
    struct UserMatch { int idx; uint16_t freq; } uMatch[4] = {};
    int uCount = 0;
    for (int i = 0; i < m_userCount; ++i) {
        if (wcsncmp(m_userWords[i], low, static_cast<size_t>(len)) == 0 &&
            wcscmp(m_userWords[i], low) != 0) {
            uint16_t fq = m_userFreq[i];
            int ins = (uCount < 4) ? uCount++ : 3;
            if (ins == 3 && uCount == 4 && fq <= uMatch[3].freq) continue;
            uMatch[ins] = { i, fq };
            for (int k = ins; k > 0 && uMatch[k].freq > uMatch[k - 1].freq; --k) {
                UserMatch t = uMatch[k]; uMatch[k] = uMatch[k - 1]; uMatch[k - 1] = t;
            }
        }
    }
    for (int i = 0; i < uCount && out->count < 4; ++i) {
        wchar_t tmp[40] = {};
        lstrcpynW(tmp, m_userWords[uMatch[i].idx], 40);
        ApplyCasePattern(word, tmp);
        PushUnique(out, tmp, false);
    }

    // 4. Built-in dictionary prefix completions
    constexpr int kDictN = static_cast<int>(sizeof(kDict) / sizeof(kDict[0]));
    for (int i = 0; i < kDictN && out->count < 4; ++i) {
        if (wcsncmp(kDict[i], low, static_cast<size_t>(len)) == 0 &&
            wcscmp(kDict[i], low) != 0) {
            wchar_t tmp[40] = {};
            lstrcpynW(tmp, kDict[i], 40);
            ApplyCasePattern(word, tmp);
            PushUnique(out, tmp, false);
        }
    }

    // 5. Fuzzy typo matches (Damerau-Levenshtein <= 2) if still slots open
    if (out->count < 4 && len >= 3) {
        int maxDist = (len >= 5) ? 2 : 1;
        struct Cand { const wchar_t* w; int d; } best[4] = {};
        int bCount = 0;
        for (int i = 0; i < kDictN; ++i) {
            const wchar_t* cand = kDict[i];
            int clen = lstrlenW(cand);
            if (clen < len - maxDist || clen > len + maxDist) continue;
            if (wcscmp(cand, low) == 0) return; // exact match already valid!
            int d = DamerauDist(low, len, cand, clen);
            if (d >= 1 && d <= maxDist) {
                int ins = bCount < 4 ? bCount++ : 3;
                if (ins == 3 && bCount == 4 && d >= best[3].d) continue;
                best[ins] = { cand, d };
                for (int k = ins; k > 0 && best[k].d < best[k - 1].d; --k) {
                    Cand t = best[k]; best[k] = best[k - 1]; best[k - 1] = t;
                }
            }
        }
        for (int i = 0; i < bCount && out->count < 4; ++i) {
            wchar_t tmp[40] = {};
            lstrcpynW(tmp, best[i].w, 40);
            ApplyCasePattern(word, tmp);
            PushUnique(out, tmp, false);
        }
    }
}

bool T9Engine::AutoCorrect(const wchar_t* word, wchar_t* outBuf, int outCap) const {
    if (!word || !outBuf || outCap <= 2) return false;
    int len = lstrlenW(word);
    if (len < 2 || len >= 30) return false;

    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);

    // 0. User custom shortcuts take absolute priority (e.g. "почта" -> "example@mail.com")
    for (int i = 0; i < m_scCount; ++i) {
        if (wcscmp(m_scAlias[i], low) == 0) {
            lstrcpynW(outBuf, m_scExp[i], outCap);
            return true;
        }
    }

    // 0b. Fix accidental inverted CapsLock ("пРИВЕТ" -> "Привет", "hELLO" -> "Hello")
    if (IsInvertedCaps(word)) {
        lstrcpynW(outBuf, low, outCap);
        outBuf[0] = UpperChar(outBuf[0]);
        // Also run typo/layout fix on the normalized lowercase word if needed
        constexpr int kTypoN = static_cast<int>(sizeof(kTypos) / sizeof(kTypos[0]));
        for (int i = 0; i < kTypoN; ++i) {
            if (wcscmp(kTypos[i].bad, low) == 0 && wcscmp(kTypos[i].good, low) != 0) {
                lstrcpynW(outBuf, kTypos[i].good, outCap);
                outBuf[0] = UpperChar(outBuf[0]);
                break;
            }
        }
        return true;
    }

    // Never overwrite valid dictionary or learned user words
    if (ExactInDict(low)) return false;
    for (int i = 0; i < m_userCount; ++i) {
        if (wcscmp(m_userWords[i], low) == 0) return false;
    }

    // 1. Explicit common typo / shorthand / phrase table
    constexpr int kTypoN = static_cast<int>(sizeof(kTypos) / sizeof(kTypos[0]));
    for (int i = 0; i < kTypoN; ++i) {
        if (wcscmp(kTypos[i].bad, low) == 0 && wcscmp(kTypos[i].good, low) != 0) {
            lstrcpynW(outBuf, kTypos[i].good, outCap);
            ApplyCasePattern(word, outBuf);
            return true;
        }
    }

    // 2. High-confidence RU<->EN layout mismatch
    bool hasLat = false, hasCyr = false;
    for (int i = 0; low[i]; ++i) {
        if (IsLatin(low[i])) hasLat = true;
        if (IsCyrillic(low[i])) hasCyr = true;
    }
    if (hasLat && !hasCyr && len >= 3) {
        wchar_t ru[40] = {};
        if (ConvertLayoutEnToRu(low, ru, 40) && ExactInDict(ru)) {
            lstrcpynW(outBuf, ru, outCap);
            ApplyCasePattern(word, outBuf);
            return true;
        }
    } else if (hasCyr && !hasLat && len >= 3) {
        wchar_t en[40] = {};
        if (ConvertLayoutRuToEn(low, en, 40) && ExactInDict(en)) {
            lstrcpynW(outBuf, en, outCap);
            ApplyCasePattern(word, outBuf);
            return true;
        }
    }

    // 3. Single-edit typo correction (distance 1 only so slang isn't aggressively mangled)
    if (len >= 4) {
        constexpr int kDictN = static_cast<int>(sizeof(kDict) / sizeof(kDict[0]));
        const wchar_t* best = nullptr;
        for (int i = 0; i < kDictN; ++i) {
            const wchar_t* cand = kDict[i];
            int clen = lstrlenW(cand);
            if (clen < len - 1 || clen > len + 1) continue;
            if (DamerauDist(low, len, cand, clen) == 1) {
                best = cand;
                break;
            }
        }
        if (best) {
            lstrcpynW(outBuf, best, outCap);
            ApplyCasePattern(word, outBuf);
            return true;
        }
    }

    return false;
}

bool T9Engine::NeedsCommaBefore(const wchar_t* word) {
    if (!word || !word[0]) return false;
    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);
    static const wchar_t* const kConj[] = {
        L"но", L"а", L"что", L"чтобы", L"потому", L"поскольку", L"хотя", L"если", L"когда",
        L"который", L"которая", L"которое", L"которые", L"однако", L"зато", L"ведь", L"пока",
        L"будто", L"словно", L"причём", L"притом",
        L"but", L"however", L"although", L"because", L"which", L"while", L"though"
    };
    for (const wchar_t* c : kConj) {
        if (wcscmp(low, c) == 0) return true;
    }
    return false;
}

bool T9Engine::NeedsCommaAfterIntro(const wchar_t* word, bool atSentenceStart) {
    if (!word || !word[0]) return false;
    wchar_t low[32] = {};
    ToLowerStr(word, low, 32);
    static const wchar_t* const kAlwaysIntro[] = {
        L"кстати", L"короче", L"вообще", L"наверное", L"кажется", L"конечно",
        L"по-моему", L"честно", L"однако", L"надеюсь", L"пожалуй", L"значит",
        L"впрочем", L"например", L"видимо", L"похоже", L"действительно",
        L"however", L"actually", L"honestly", L"anyway", L"probably", L"obviously"
    };
    for (const wchar_t* w : kAlwaysIntro) {
        if (wcscmp(low, w) == 0) return true;
    }
    if (atSentenceStart) {
        static const wchar_t* const kStartIntro[] = {
            L"привет", L"здравствуйте", L"здравствуй", L"извини", L"извините",
            L"прости", L"простите", L"спасибо", L"пожалуйста", L"благодарю",
            L"слушай", L"смотри", L"знаешь", L"да", L"нет", L"приветствие", L"ладно",
            L"hello", L"hi", L"hey", L"sorry", L"thanks", L"please", L"yes", L"no", L"well"
        };
        for (const wchar_t* w : kStartIntro) {
            if (wcscmp(low, w) == 0) return true;
        }
    }
    return false;
}

bool T9Engine::IsQuestionSentence(const wchar_t* sentence) {
    if (!sentence || !sentence[0]) return false;
    while (*sentence == L' ' || *sentence == L'\t') ++sentence;
    wchar_t first[32] = {};
    int fi = 0;
    while (sentence[fi] && IsWordChar(sentence[fi]) && fi < 30) {
        first[fi] = LowerChar(sentence[fi]);
        ++fi;
    }
    first[fi] = 0;
    static const wchar_t* const kQStart[] = {
        L"как", L"что", L"где", L"когда", L"почему", L"зачем", L"кто", L"куда",
        L"откуда", L"сколько", L"какой", L"какая", L"какое", L"какие", L"чей", L"разве",
        L"неужели", L"можно", L"будешь", L"будем", L"пойдешь", L"пойдёшь", L"сможешь", L"хочешь",
        L"how", L"what", L"where", L"when", L"why", L"who", L"which",
        L"can", L"could", L"would", L"do", L"does", L"did", L"is", L"are", L"will", L"have"
    };
    for (const wchar_t* q : kQStart) {
        if (wcscmp(first, q) == 0) return true;
    }
    // Check Russian question particle "ли" anywhere as standalone word
    wchar_t lowAll[256] = {};
    ToLowerStr(sentence, lowAll, 256);
    if (wcsstr(lowAll, L" ли ") != nullptr) return true;
    int allLen = lstrlenW(lowAll);
    if (allLen >= 3 && wcscmp(lowAll + allLen - 3, L" ли") == 0) return true;
    return false;
}

wchar_t T9Engine::SentenceEndPunct(const wchar_t* sentence) {
    return IsQuestionSentence(sentence) ? L'?' : L'.';
}

} // namespace ds
