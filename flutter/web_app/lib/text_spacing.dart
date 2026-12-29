import 'package:material_ui/material_ui.dart';

/// Shows [child] without the line height that Flutter finds by mistake when a
/// browser enlarges only the text, such as Firefox with "Zoom text only".
///
/// Flutter measures a line of 100 px beside a font of 16 px, and takes any
/// other ratio for a wish of the user. Firefox rounds the enlarged font, so
/// at 133% the ratio is 6.249, and each line of text gets that many times as
/// high as its font.
class TextSpacing extends StatelessWidget {
  const TextSpacing({super.key, required this.child});

  final Widget child;

  static const _measured = 100 / 16;

  @override
  Widget build(BuildContext context) {
    final data = MediaQuery.of(context);
    final found = data.lineHeightScaleFactorOverride;
    return MediaQuery(
      data: data.applyTextStyleOverrides(
        lineHeightScaleFactorOverride:
            found != null && (found - _measured).abs() < 0.05 ? null : found,
        letterSpacingOverride: data.letterSpacingOverride,
        wordSpacingOverride: data.wordSpacingOverride,
        paragraphSpacingOverride: data.paragraphSpacingOverride,
      ),
      child: child,
    );
  }
}
