const express = require('express');
const cors = require('cors');
const path = require('path');
const engine = require('./food-engine');

const app = express();
app.use(cors());
app.use(express.json());
app.use(express.static(path.join(__dirname, '..', 'public')));

// API: 获取今日排敏信息
app.get('/api/today', (req, res) => {
  try {
    const result = engine.getTodayInfo();
    res.json({ success: true, data: result });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取排敏进度
app.get('/api/progress', (req, res) => {
  try {
    const result = engine.getProgress();
    res.json({ success: true, data: result });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取完整排敏日历
app.get('/api/schedule', (req, res) => {
  try {
    const schedule = engine.calculateSchedule();
    res.json({ success: true, data: schedule });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取已解锁食材库
app.get('/api/unlocked-foods', (req, res) => {
  try {
    const foods = engine.getUnlockedFoods();
    res.json({ success: true, data: foods });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取日历视图数据
app.get('/api/calendar', (req, res) => {
  try {
    const { start, end } = req.query;
    const data = engine.getCalendarData(start, end);
    res.json({ success: true, data });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 标记/取消疫苗日期
app.post('/api/vaccine', (req, res) => {
  try {
    const { date, action } = req.body; // action: 'add' | 'remove'
    const userData = engine.loadUserData();

    if (!userData.vaccineDates) {
      userData.vaccineDates = [];
    }

    if (action === 'add') {
      if (!userData.vaccineDates.includes(date)) {
        userData.vaccineDates.push(date);
        userData.vaccineDates.sort();
      }
    } else if (action === 'remove') {
      userData.vaccineDates = userData.vaccineDates.filter(d => d !== date);
    }

    engine.saveUserData(userData);

    // 重新计算排敏日历
    const schedule = engine.calculateSchedule();
    res.json({ success: true, data: { vaccineDates: userData.vaccineDates, schedule } });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取疫苗日期列表
app.get('/api/vaccine-dates', (req, res) => {
  try {
    const userData = engine.loadUserData();
    res.json({ success: true, data: userData.vaccineDates || [] });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

// API: 获取排敏配置
app.get('/api/config', (req, res) => {
  try {
    const plan = engine.loadPlan();
    const userData = engine.loadUserData();
    res.json({
      success: true,
      data: {
        startDate: userData.userSettings.startDate || plan.startDate,
        vaccineRule: plan.vaccineRule,
        phases: plan.phases
      }
    });
  } catch (err) {
    res.status(500).json({ success: false, error: err.message });
  }
});

const PORT = process.env.PORT || 3456;
app.listen(PORT, () => {
  console.log(`🍼 宝宝辅食排敏助手已启动: http://localhost:${PORT}`);
});