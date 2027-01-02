/*
	Copyright 2006-2026 The QElectroTech Team
	This file is part of QElectroTech.

	QElectroTech is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.

	QElectroTech is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with QElectroTech.  If not, see <http://www.gnu.org/licenses/>.
*/
/*
	The box naming where a cable goes on the terminal plans, turned with its
	text by quarter turns: a setting of the project, lying by default.
*/
#include "qetapptest.h"

#include "TerminalStrip/GraphicsItem/terminalstripdrawerhelpers.h"
#include "TerminalStrip/GraphicsItem/trueterminalstrip.h"
#include "TerminalStrip/realterminal.h"
#include "TerminalStrip/terminalstrip.h"
#include "TerminalStrip/ui/ConfigPage/terminalstripprojectconfigpage.h"
#include "cable/cable.h"
#include "project/projectpropertieshandler.h"
#include "qetgraphicsitem/conductor.h"
#include "qetgraphicsitem/element.h"
#include "qetgraphicsitem/terminal.h"
#include "qetproject.h"

#include <QComboBox>
#include <QDomDocument>
#include <QPaintEngine>
#include <QPainter>
#include <QSignalSpy>

using TerminalStripDrawer::Helpers::CableCell;
using DrawStyle = TerminalStripLayoutPattern::DrawStyle;

namespace
{
	struct Text
	{
		QString text;
		QRectF place;
		int turn;	///< how far it is turned clockwise, in degrees
		qreal height;	///< height of its font
	};

		//A painter which draws nothing and keeps the texts and the
		//rectangles it is given, each with the place it takes
	class Recorder : public QPaintEngine
	{
		public:
			Recorder() : QPaintEngine(QPaintEngine::AllFeatures) {}
			bool begin(QPaintDevice *) override {return true;}
			bool end() override {return true;}
			void updateState(const QPaintEngineState &state) override {
				if (state.state() & DirtyTransform) transform = state.transform();
			}
			void drawPixmap(const QRectF &, const QPixmap &, const QRectF &) override {}
			void drawPolygon(const QPointF *, int, PolygonDrawMode) override {}
			void drawLines(const QLineF *, int) override {}
			void drawEllipse(const QRectF &) override {}
			Type type() const override {return User;}
			void drawTextItem(const QPointF &at, const QTextItem &item) override {
				const QLineF along = transform.map(QLineF{0, 0, 100, 0});
				texts.append({item.text().trimmed(), transform.mapRect(
					QRectF{at.x(), at.y() - item.ascent(), item.width(),
						   item.ascent() + item.descent()}),
					(360 - qRound(along.angle())) % 360,
					item.ascent() + item.descent()});
			}
			void drawRects(const QRectF *drawn, int count) override {
				for (int i = 0 ; i < count ; ++i)
					rects << transform.mapRect(drawn[i]);
			}
			QTransform transform;
			QList<Text> texts;
			QList<QRectF> rects;
	};

	class Recording : public QPaintDevice
	{
		public:
			QPaintEngine *paintEngine() const override {return &m_engine;}
			const Text *text(const QString &wanted) const
			{
				for (const auto &drawn : m_engine.texts)
					if (drawn.text == wanted) return &drawn;
				return nullptr;
			}
				//The box around a text, null when there is none
			QRectF boxOf(const Text &text) const
			{
				for (const auto &rect : m_engine.rects)
					if (rect.adjusted(-.5, -.5, .5, .5).contains(text.place))
						return rect;
				return {};
			}
			mutable Recorder m_engine;
		protected:
			int metric(PaintDeviceMetric metric) const override
			{
				switch (metric) {
					case PdmWidth: case PdmHeight: return 4000;
					case PdmDepth: return 32;
					case PdmDevicePixelRatio: return 1;
					case PdmDpiX: case PdmDpiY:
					case PdmPhysicalDpiX: case PdmPhysicalDpiY: return 96;
					default: return QPaintDevice::metric(metric);
				}
			}
	};

		//A terminal whose cable goes to the given lines
	class TargetTerminal : public TerminalStripDrawer::AbstractRealTerminalInterface
	{
		public:
			explicit TargetTerminal(const QVector<QString> &lines) :
				m_lines(lines) {}
			QString label() const override {return {};}
			bool isBridged() const override {return false;}
			TerminalStripDrawer::AbstractBridgeInterface *bridge() const override {
				return nullptr;
			}
			QString xref() const override {return {};}
			using AbstractRealTerminalInterface::cableTarget;
			QVector<QString> cableTarget() const override {return m_lines;}
		private:
			QVector<QString> m_lines;
	};

	const QStringList target{QStringLiteral("Plant"),
							 QStringLiteral("A place with quite a long name"),
							 QStringLiteral("M1")};
}

class tst_terminalplantargetrotation : public QObject
{
	Q_OBJECT

	QETProject *m_project = nullptr;
	Cable *m_cable = nullptr;

	TerminalStripLayoutsHandler &handler() const {
		return m_project->projectPropertiesHandler().terminalStripLayoutHandler();
	}
	TerminalStrip *strip() const {return m_project->terminalStrip().first();}
	static CableCell cell(qreal x, const QString &name,
						  const QStringList &lines)
	{
		CableCell cell;
		cell.x = x;
		cell.bottom = 200;
		cell.cable = name;
		cell.cable_uuid = QUuid::createUuid();
		cell.terminal = QSharedPointer<TargetTerminal>::create(
			QVector<QString>(lines.cbegin(), lines.cend()));
		return cell;
	}
	static void draw(Recording &device, const QVector<CableCell> &cells,
					 const TerminalStripLayoutPattern &layout, bool above)
	{
		QPainter painter(&device);
		painter.setFont(layout.font());
		TerminalStripDrawer::Helpers::drawCables(&painter, cells, layout, above);
	}

private slots:
		//A wire of the first strip becomes the core of a cable
	void init()
	{
		const QString fixture = QFINDTESTDATA("fixtures/every_feature.qet");
		QVERIFY(!fixture.isEmpty());
		m_project = new QETProject(fixture);
		QCOMPARE(m_project->state(), QETProject::Ok);
		Conductor *wire = nullptr;
		for (const auto &real : strip()->realTerminals()) {
			if (!real->element()) continue;
			for (auto *terminal : real->element()->terminals())
				if (!wire && !terminal->conductors().isEmpty())
					wire = terminal->conductors().first();
		}
		QVERIFY(wire);
		m_cable = m_project->newCable();
		m_cable->setDesignation(QStringLiteral("W1"));
		m_cable->setCoreCount(3);
		CableCore core;
		core.core = 0;
		core.conductor = wire->uuid();
		m_cable->setCores({core});
		QCOMPARE(handler().defaultLayout()->m_cable_target_rotation, 0);
	}

	void cleanup()
	{
		delete m_project;
		m_project = nullptr;
	}

	void turnedWithItsText_data()
	{
		QTest::addColumn<int>("rotation");
		QTest::addColumn<bool>("above");
		for (const int rotation : {0, 90, 180, 270})
			for (const bool above : {false, true})
				QTest::addRow("%d, %s", rotation, above ? "above" : "below")
					<< rotation << above;
	}
	void turnedWithItsText()
	{
		QFETCH(int, rotation);
		QFETCH(bool, above);
		TerminalStripLayoutPattern layout;
		layout.m_cable_target_rotation = rotation;
		Recording device;
		draw(device, {cell(100, QStringLiteral("W1"), target)}, layout, above);

		const Text *lines[3];
		for (int i = 0 ; i < 3 ; ++i) {
			lines[i] = device.text(target.at(i));
			QVERIFY2(lines[i], qPrintable(target.at(i)));
			QCOMPARE(lines[i]->turn, rotation);
				//All of them in the one box
			QVERIFY(!device.boxOf(*lines[i]).isNull());
			QCOMPARE(device.boxOf(*lines[i]), device.boxOf(*lines[0]));
				//And none smaller than the writing of the strip
			QCOMPARE(lines[i]->height, device.text(QStringLiteral("W1"))->height);
		}
		QCOMPARE(device.text(QStringLiteral("W1"))->turn, 270);

			//Lying or standing, in the middle of the cable
		const QRectF box = device.boxOf(*lines[0]);
		QCOMPARE(box.width() > box.height(), rotation % 180 == 0);
		QCOMPARE(box.center().x(), 100.);

			//The second line follows the first one the way the box is turned
		const QPointF next = lines[1]->place.center() - lines[0]->place.center();
		switch (rotation) {
			case 0:   QVERIFY(next.y() > 5);  break;
			case 90:  QVERIFY(next.x() < -5); break;
			case 180: QVERIFY(next.y() < -5); break;
			default:  QVERIFY(next.x() > 5);  break;
		}

			//It hangs on its cable at the same place, however it is turned
		TerminalStripLayoutPattern lying;
		Recording before;
		draw(before, {cell(100, QStringLiteral("W1"), target)}, lying, above);
		const QRectF lying_box = before.boxOf(*before.text(target.first()));
		if (above) {
			QCOMPARE(box.bottom(), lying_box.bottom());
		} else {
			QCOMPARE(box.top(), lying_box.top());
		}
	}

		//Neighbours whose boxes are wider than the terminals: none is
		//drawn over another one
	void closeCables()
	{
		TerminalStripLayoutPattern layout;
		for (const int rotation : {90, 180, 270}) {
			layout.m_cable_target_rotation = rotation;
			for (const bool above : {false, true}) {
				Recording device;
				draw(device, {cell(100, QStringLiteral("W1"), target),
							  cell(120, QStringLiteral("W2"), target),
							  cell(140, QStringLiteral("W3"), target)},
					 layout, above);
				const auto &boxes = device.m_engine.rects;
				QCOMPARE(boxes.size(), 3);
				for (int i = 0 ; i < boxes.size() ; ++i)
					for (int j = 0 ; j < i ; ++j)
						QVERIFY(!boxes.at(i).intersects(boxes.at(j)));
			}
		}
	}

		//The plan keeps the room the turned box needs, in every style
	void insideThePlan_data()
	{
		QTest::addColumn<int>("style");
		QTest::addColumn<int>("rotation");
		QTest::addColumn<bool>("above");
		for (const auto style : {DrawStyle::Schematic, DrawStyle::RealisticPushIn,
								 DrawStyle::RealisticScrew})
			for (const int rotation : {90, 180, 270})
				for (const bool above : {false, true})
					QTest::addRow("style %d, %d, %s", int(style), rotation,
								  above ? "above" : "below")
						<< int(style) << rotation << above;
	}
	void insideThePlan()
	{
		QFETCH(int, style);
		QFETCH(int, rotation);
		QFETCH(bool, above);
		auto data = strip()->data();
		data.setCableAbove(m_cable->uuid().toString(), above);
		strip()->setData(data);

			//A target typed in by hand, or the one the project works out
		const QString typed(60, QLatin1Char('M'));
		QString written;
		for (const auto &real : strip()->realTerminals()) {
			if (real->cableConnections().isEmpty()) continue;
			auto element_data = real->element()->elementData();
			element_data.m_informations.addValue(
				RealTerminal::cableTargetInfoKey(), typed);
			real->element()->setElementData(element_data);
			const auto lines = real->cableTarget(m_cable->uuid());
			if (!lines.isEmpty()) written = lines.first();
		}
		QVERIFY(!written.isEmpty());

		handler().defaultLayout()->m_cable_target_rotation = rotation;
		TerminalStripDrawer::TerminalStripDrawer plan{
			QSharedPointer<TerminalStripDrawer::TrueTerminalStrip>::create(strip()),
			handler().defaultLayout()};
		plan.setDrawStyle(static_cast<DrawStyle>(style));
		Recording device;
		QPainter painter(&device);
		plan.paint(&painter);
		painter.end();
		const Text *drawn = nullptr;
		for (const auto &text : device.m_engine.texts)
			if (text.text == written && text.turn == rotation
				&& !device.boxOf(text).isNull()) drawn = &text;
		QVERIFY(drawn);
		QVERIFY(plan.boundingRect().contains(device.boxOf(*drawn)));
	}

	void savedAndLoaded()
	{
		const auto written = [this] {
			QDomDocument document;
			auto root = document.createElement(QStringLiteral("project"));
			document.appendChild(root);
			handler().toXml(root);
			return document;
		};
			//A project which does not use it says nothing of it
		const QDomDocument without = written();
		QVERIFY(!without.toString().contains(
			QStringLiteral("cable_target_rotation")));
		TerminalStripLayoutsHandler loaded;
		for (const int rotation : {90, 180, 270}) {
			handler().defaultLayout()->m_cable_target_rotation = rotation;
			loaded.fromXml(written().documentElement());
			QCOMPARE(loaded.defaultLayout()->m_cable_target_rotation, rotation);
			QCOMPARE(loaded.connectorLayout()->m_cable_target_rotation, rotation);
		}
		loaded.fromXml(without.documentElement());
		QCOMPARE(loaded.defaultLayout()->m_cable_target_rotation, 0);
		QCOMPARE(loaded.connectorLayout()->m_cable_target_rotation, 0);

			//Nothing between the quarter turns
		handler().defaultLayout()->m_cable_target_rotation = 45;
		loaded.fromXml(written().documentElement());
		QCOMPARE(loaded.defaultLayout()->m_cable_target_rotation, 0);
	}

	void theListOfTheProject()
	{
		const QString name = QStringLiteral("m_cable_target_rotation_cb");
		TerminalStripProjectConfigPage page(m_project);
		auto *list = page.findChild<QComboBox *>(name);
		QVERIFY(list);
		QCOMPARE(list->count(), 4);
		QCOMPARE(list->currentText(), QStringLiteral("0°"));
		m_project->setModified(false);
		QSignalSpy changed(&handler(), &TerminalStripLayoutsHandler::changed);
		for (const int rotation : {90, 180, 270, 0, 270}) {
			changed.clear();
			list->setCurrentText(QStringLiteral("%1°").arg(rotation));
			QCOMPARE(handler().defaultLayout()->m_cable_target_rotation, rotation);
			QCOMPARE(changed.size(), 1);
		}
		QVERIFY(m_project->projectOptionsWereModified());

		TerminalStripProjectConfigPage again(m_project);
		list = again.findChild<QComboBox *>(name);
		QVERIFY(list);
		QCOMPARE(list->currentText(), QStringLiteral("270°"));
	}
};

QET_APP_TEST_MAIN(tst_terminalplantargetrotation)
#include "tst_terminalplantargetrotation.moc"
