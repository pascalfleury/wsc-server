import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_web_app/text_spacing.dart';

void main() {
  Future<double?> lineHeight(WidgetTester tester, double? found) async {
    late MediaQueryData data;
    await tester.pumpWidget(
      MediaQuery(
        data: MediaQueryData(
          lineHeightScaleFactorOverride: found,
          letterSpacingOverride: 2,
        ),
        child: TextSpacing(
          child: Builder(
            builder: (context) {
              data = MediaQuery.of(context);
              return const SizedBox();
            },
          ),
        ),
      ),
    );
    expect(data.letterSpacingOverride, 2);
    return data.lineHeightScaleFactorOverride;
  }

  testWidgets('ignores the line height that comes from rounding', (
    tester,
  ) async {
    // Firefox, only the text at 133%: 133px / 21.2833px.
    expect(await lineHeight(tester, 133 / 21.2833), isNull);
  });

  testWidgets('keeps the line height that the user wants', (tester) async {
    expect(await lineHeight(tester, 1.5), 1.5);
    expect(await lineHeight(tester, null), isNull);
  });
}
