const fs = require('fs');
const path = require('path');
const dayjs = require('dayjs');
const customParseFormat = require('dayjs/plugin/customParseFormat');
dayjs.extend(customParseFormat);

const PLAN_PATH = path.join(__dirname, 'data', 'food-plan.json');
const USER_DATA_PATH = path.join(__dirname, 'data', 'user-data.json');

function loadPlan() {
  return JSON.parse(fs.readFileSync(PLAN_PATH, 'utf-8'));
}

function loadUserData() {
  return JSON.parse(fs.readFileSync(USER_DATA_PATH, 'utf-8'));
}

function saveUserData(data) {
  fs.writeFileSync(USER_DATA_PATH, JSON.stringify(data, null, 2), 'utf-8');
}

// 计算从startDate开始，每个phase的排敏日期范围
// 疫苗冻结期：疫苗当天+后2天不切换到新阶段，但当前阶段排敏继续
function calculateSchedule() {
  const plan = loadPlan();
  const userData = loadUserData();
  const startDate = dayjs(userData.userSettings.startDate || plan.startDate);
  const vaccineDates = new Set(userData.vaccineDates || []);
  const freezeDays = plan.vaccineRule.freezeDays;

  const schedule = [];
  let currentDate = startDate;

  for (const phase of plan.phases) {
    const phaseDays = phase.testDays || 3;
    const phaseStart = currentDate.clone();
    const dailyFoods = [];
    let cursor = currentDate.clone();

    // 先填充当前阶段的排敏日期（疫苗期间排敏不中断）
    for (let d = 0; d < phaseDays; d++) {
      const dateStr = cursor.format('YYYY-MM-DD');

      let foodName;
      let subStage = null;

      if (phase.subStages) {
        let dayOffset = 0;
        for (const sub of phase.subStages) {
          if (d < dayOffset + sub.days) {
            foodName = `${phase.testFood}（${sub.name}）`;
            subStage = sub.name;
            break;
          }
          dayOffset += sub.days;
        }
      } else {
        foodName = phase.testFood;
      }

      dailyFoods.push({
        date: dateStr,
        food: foodName,
        subStage: subStage,
        phaseId: phase.id,
        phaseName: phase.name,
        icon: phase.icon,
        status: 'normal',
        note: ''
      });

      cursor = cursor.add(1, 'day');
    }

    schedule.push({
      phaseId: phase.id,
      phaseName: phase.name,
      icon: phase.icon,
      testFood: phase.testFood,
      otherFoods: phase.otherFoods,
      tips: phase.tips,
      subStages: phase.subStages || null,
      days: phaseDays,
      startDate: phaseStart.format('YYYY-MM-DD'),
      endDate: cursor.subtract(1, 'day').format('YYYY-MM-DD'),
      dailyFoods: dailyFoods,
    });

    // 阶段结束后，检查是否需要疫苗冻结（延后下一阶段的起始日期）
    // 如果下一阶段的起始日在疫苗冻结期内，跳过冻结日
    while (isInVaccineFreeze(cursor.format('YYYY-MM-DD'), vaccineDates, freezeDays)) {
      cursor = cursor.add(1, 'day');
    }

    currentDate = cursor;
  }

  return schedule;
}

function isInVaccineFreeze(dateStr, vaccineDates, freezeDays) {
  const date = dayjs(dateStr);
  for (const vd of vaccineDates) {
    const vaccineDay = dayjs(vd);
    const diff = date.diff(vaccineDay, 'day');
    // 疫苗当天(0) + 后1天(1) + 后2天(2) = 3天
    if (diff >= 0 && diff < freezeDays) {
      return true;
    }
  }
  return false;
}

// 获取今日排敏信息
function getTodayInfo() {
  const schedule = calculateSchedule();
  const todayStr = dayjs().format('YYYY-MM-DD');

  // 查找今天在哪个phase的dailyFoods里
  for (const phase of schedule) {
    for (const food of phase.dailyFoods) {
      if (food.date === todayStr) {
        return {
          today: food,
          phase: phase
        };
      }
    }
  }

  // 可能还没开始，或者已结束
  const firstPhase = schedule[0];
  const lastPhase = schedule[schedule.length - 1];

  if (dayjs(todayStr).isBefore(firstPhase.dailyFoods[0].date)) {
    return {
      today: {
        date: todayStr,
        food: null,
        status: 'before_start',
        note: '排敏尚未开始'
      },
      phase: null
    };
  }

  return {
    today: {
      date: todayStr,
      food: null,
      status: 'completed',
      note: '所有排敏已完成！'
    },
    phase: null
  };
}

// 获取解锁的食材库
function getUnlockedFoods() {
  const schedule = calculateSchedule();
  const todayStr = dayjs().format('YYYY-MM-DD');

  const unlocked = [];

  for (const phase of schedule) {
    const phaseEndDate = phase.endDate;
    const isUnlocked = dayjs(todayStr).isAfter(dayjs(phaseEndDate));

    const phaseStartDate = phase.startDate;
    const isCurrent = dayjs(todayStr).isSame(dayjs(phaseStartDate)) ||
      (dayjs(todayStr).isAfter(dayjs(phaseStartDate)) && !dayjs(todayStr).isAfter(dayjs(phaseEndDate)));

    unlocked.push({
      phaseId: phase.phaseId,
      phaseName: phase.phaseName,
      icon: phase.icon,
      category: phase.phaseName,
      testFood: phase.testFood,
      otherFoods: phase.otherFoods,
      unlocked: isUnlocked,
      isCurrent: isCurrent,
      completedDate: isUnlocked ? phaseEndDate : null,
      tips: phase.tips
    });
  }

  return unlocked;
}

// 获取排敏进度百分比
function getProgress() {
  const plan = loadPlan();
  const totalDays = plan.phases.reduce((sum, p) => sum + (p.testDays || 3), 0);

  const schedule = calculateSchedule();
  const todayStr = dayjs().format('YYYY-MM-DD');

  let completedDays = 0;
  for (const phase of schedule) {
    for (const food of phase.dailyFoods) {
      if (food.date < todayStr) {
        completedDays++;
      }
    }
  }

  // 计算疫苗冻结顺延的天数
  const firstDay = schedule[0]?.dailyFoods[0]?.date;
  const lastDay = schedule[schedule.length - 1]?.dailyFoods[schedule[schedule.length - 1].dailyFoods.length - 1]?.date;
  const totalSpan = dayjs(lastDay).diff(dayjs(firstDay), 'day') + 1;
  const freezeDays = totalSpan - totalDays;

  return {
    completedDays: completedDays,
    totalDays: totalDays,
    percent: totalDays > 0 ? Math.round((completedDays / totalDays) * 100) : 0,
    normalDays: totalDays,
    freezeDays: Math.max(0, freezeDays)
  };
}

// 获取日历视图数据（指定范围）
function getCalendarData(start, end) {
  const schedule = calculateSchedule();
  const userData = loadUserData();
  const vaccineDates = new Set(userData.vaccineDates || []);
  const freezeDays = (loadPlan().vaccineRule || {}).freezeDays || 3;

  // 建立日期→排敏条目映射
  const scheduledMap = {};
  for (const phase of schedule) {
    for (const food of phase.dailyFoods) {
      scheduledMap[food.date] = {
        food: food.food,
        icon: phase.icon,
        phaseName: phase.phaseName,
        phaseId: phase.phaseId,
        phaseColor: getPhaseColor(phase.phaseId),
        subStage: food.subStage,
        status: 'normal',
        note: ''
      };
    }
  }

  // 按日期顺序生成完整的日历数据
  const startDate = dayjs(start);
  const endDate = dayjs(end);
  const allEntries = [];
  let prevFoodInfo = null; // 上一天吃的什么
  let cursor = startDate.clone();

  while (cursor.isBefore(endDate.add(1, 'day'))) {
    const dateStr = cursor.format('YYYY-MM-DD');

    if (scheduledMap[dateStr]) {
      const entry = scheduledMap[dateStr];
      allEntries.push({
        date: dateStr,
        food: entry.food,
        subStage: entry.subStage,
        phaseId: entry.phaseId,
        phaseName: entry.phaseName,
        icon: entry.icon,
        status: entry.status,
        note: entry.note,
        phaseColor: entry.phaseColor,
        isVaccine: vaccineDates.has(dateStr),
        isFreeze: false
      });
      prevFoodInfo = { food: entry.food, icon: entry.icon };
    } else if (isInVaccineFreeze(dateStr, vaccineDates, freezeDays)) {
      // 疫苗后冻结期，继续吃上一种食材
      const pf = prevFoodInfo || {};
      allEntries.push({
        date: dateStr,
        food: pf.food ? `(继续)${pf.food}` : '',
        subStage: null,
        phaseId: '',
        phaseName: '疫苗后恢复',
        icon: pf.icon || '⏸',
        status: 'vaccine_freeze',
        note: pf.food ? `继续吃${pf.food}` : '',
        phaseColor: '#FFCDD2',
        isVaccine: false,
        isFreeze: true
      });
      // prevFoodInfo 保持不变（冻结期间继续吃同一种）
    } else if (vaccineDates.has(dateStr)) {
      // 疫苗日但没有排敏（保护性处理）
      const pf = prevFoodInfo || {};
      allEntries.push({
        date: dateStr,
        food: pf.food || '',
        subStage: null,
        phaseId: '',
        phaseName: '疫苗日',
        icon: '💉',
        status: 'vaccine',
        note: `继续吃${pf.food || ''}`,
        phaseColor: '#F44336',
        isVaccine: true,
        isFreeze: false
      });
    }

    cursor = cursor.add(1, 'day');
  }

  return allEntries;
}

const phaseColors = [
  '#4CAF50', '#F44336', '#8BC34A', '#FFC107', '#FF9800',
  '#4CAF50', '#9C27B0', '#00BCD4', '#2196F3', '#FF9800',
  '#E91E63', '#795548', '#3F51B5', '#FF5722', '#607D8B'
];

function getPhaseColor(phaseId) {
  const plan = loadPlan();
  const idx = plan.phases.findIndex(p => p.id === phaseId);
  return phaseColors[idx % phaseColors.length];
}

module.exports = {
  calculateSchedule,
  getTodayInfo,
  getUnlockedFoods,
  getProgress,
  getCalendarData,
  loadUserData,
  saveUserData,
  loadPlan
};